#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

namespace fs = std::filesystem;
volatile sig_atomic_t reload_requested = 0;
volatile sig_atomic_t stop_requested = 0;
void on_signal(int sig) { if (sig == SIGHUP) reload_requested = 1; else stop_requested = 1; }
struct Event { std::string key, text; std::time_t start; long period; };

std::vector<Event> read_config(const fs::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open config: " + path.string());
    std::vector<Event> events;
    std::string line;
    unsigned n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (line.find_first_not_of(" \t\r") == std::string::npos || line[line.find_first_not_of(" \t")] == '#') continue;
        std::istringstream s(line);
        std::string date, time, first, text;
        if (!(s >> date >> time >> first)) throw std::runtime_error("invalid config line " + std::to_string(n));
        std::tm tm{}; tm.tm_isdst = -1;
        std::istringstream stamp(date + " " + time);
        stamp >> std::get_time(&tm, "%Y-%m-%d %H:%M");
        if (stamp.fail() || date.size() != 10 || time.size() != 5) throw std::runtime_error("invalid date/time at line " + std::to_string(n));
        const auto start = std::mktime(&tm);
        std::ostringstream canonical;
        canonical << std::put_time(&tm, "%Y-%m-%d %H:%M");
        if (start == -1 || canonical.str() != date + " " + time) throw std::runtime_error("invalid calendar date at line " + std::to_string(n));
        long period = 0;
        if (first == "-h" || first == "-d" || first == "-w") {
            period = first == "-h" ? 3600 : first == "-d" ? 86400 : 604800;
            std::getline(s >> std::ws, text);
        } else {
            std::string tail; std::getline(s, tail); text = first + tail;
        }
        if (text.empty()) throw std::runtime_error("empty event at line " + std::to_string(n));
        const std::string key = date + " " + time + " " + std::to_string(period) + " " + text;
        if (std::none_of(events.begin(), events.end(), [&](const Event& e){ return e.key == key; })) events.push_back({key,text,start,period});
    }
    return events;
}

class Daemon {
    fs::path config, pidfile, lockfile, instancefile, statefile, identityfile;
    std::vector<Event> events;
    std::map<std::string,std::time_t> delivered;
    int interval = 10;
    Daemon() = default;
    static std::string process_start(pid_t pid) {
        if (pid <= 1) return {};
        std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
        std::string line, field;
        std::getline(in, line);
        auto end = line.rfind(')');
        if (end == std::string::npos) return {};
        std::istringstream stat(line.substr(end + 2));
        for (int i = 3; i <= 22; ++i) {
            if (!(stat >> field) || (i == 3 && (field == "Z" || field == "X"))) return {};
        }
        return field;
    }
    static std::string executable(pid_t pid) {
        std::error_code ec;
        std::string name = fs::read_symlink("/proc/" + std::to_string(pid) + "/exe", ec).string();
        if (ec) return {};
        const std::string deleted = " (deleted)";
        if (name.size() >= deleted.size() && name.compare(name.size()-deleted.size(), deleted.size(), deleted) == 0)
            name.resize(name.size()-deleted.size());
        return name;
    }
    static struct flock instance_lock() {
        struct flock l{}; l.l_type = F_WRLCK; l.l_whence = SEEK_SET; return l;
    }
    static pid_t lock_owner(int fd) {
        auto l = instance_lock();
        if (fcntl(fd, F_GETLK, &l) < 0) throw std::runtime_error("cannot inspect instance lock");
        return l.l_type == F_UNLCK ? 0 : l.l_pid;
    }
    void load_state() {
        delivered.clear();
        if (!fs::exists(statefile)) return;
        std::ifstream in(statefile);
        if (!in) throw std::runtime_error("cannot read notification state");
        std::string key;
        std::time_t due;
        while (in >> std::ws && in.peek() != EOF) {
            if (!(in >> std::quoted(key) >> due)) throw std::runtime_error("invalid notification state");
            delivered[key] = due;
        }
        if (in.bad()) throw std::runtime_error("cannot read notification state");
    }
    void save_state() {
        auto temp = statefile.string() + ".tmp";
        {
            std::ofstream out(temp, std::ios::trunc);
            for (const auto& entry : delivered) out << std::quoted(entry.first) << ' ' << entry.second << '\n';
            out.close();
            if (!out) throw std::runtime_error("cannot write notification state");
        }
        if (rename(temp.c_str(), statefile.c_str()) < 0) throw std::runtime_error("cannot replace notification state");
    }
    void notify(const Event& e) {
        syslog(LOG_INFO, "Reminder: %s", e.text.c_str());
        if (const char* path = std::getenv("REMINDER_TEST_LOG")) {
            std::ofstream out(path, std::ios::app);
            out << e.text << '\n';
            if (!out) syslog(LOG_ERR, "cannot write notification log");
            return;
        }
        const pid_t child = fork();
        if (child < 0) { syslog(LOG_ERR, "notification fork failed: %m"); return; }
        if (child == 0) {
            execlp("x-terminal-emulator", "x-terminal-emulator", "-e", "/bin/sh", "-c", "printf '%s\\n' \"$1\"; printf '\\nPress Enter to close...'; read -r answer", "reminder", e.text.c_str(), static_cast<char*>(nullptr));
            syslog(LOG_ERR, "cannot launch terminal: %m");
            _exit(127);
        }
    }
    void tick() {
        const std::time_t now = std::time(nullptr);
        for (const auto& e : events) {
            if (now < e.start) continue;
            const auto due = e.period ? e.start + (now-e.start)/e.period*e.period : e.start;
            if (now-due >= 60) continue;
            auto it = delivered.find(e.key);
            if (it != delivered.end() && it->second >= due) continue;
            const bool had_value = it != delivered.end();
            const auto previous = had_value ? it->second : 0;
            delivered[e.key] = due;
            try { save_state(); }
            catch (const std::exception& error) {
                if (had_value) delivered[e.key] = previous; else delivered.erase(e.key);
                syslog(LOG_ERR, "%s", error.what());
                continue;
            }
            notify(e);
        }
    }
    void install_signals() {
        struct sigaction action{}; action.sa_handler=on_signal; sigemptyset(&action.sa_mask);
        if (sigaction(SIGHUP,&action,nullptr) || sigaction(SIGTERM,&action,nullptr) || sigaction(SIGINT,&action,nullptr)) throw std::runtime_error("sigaction failed");
        struct sigaction child{}; child.sa_handler=SIG_IGN; child.sa_flags=SA_NOCLDWAIT; sigemptyset(&child.sa_mask);
        if (sigaction(SIGCHLD,&child,nullptr)) throw std::runtime_error("sigaction SIGCHLD failed");
    }
    void loop() {
        while (!stop_requested) {
            if (reload_requested) {
                reload_requested=0;
                try { auto next=read_config(config); events=std::move(next); syslog(LOG_INFO,"config reloaded"); }
                catch(const std::exception& e){syslog(LOG_ERR,"reload: %s",e.what());}
            }
            tick();
            struct timespec delay{interval,0};
            if (!stop_requested && !reload_requested) nanosleep(&delay,nullptr);
        }
        syslog(LOG_INFO,"daemon stopped");
        std::error_code ec; fs::remove(pidfile,ec); fs::remove(identityfile,ec);
        closelog();
    }
public:
    Daemon(const Daemon&) = delete;
    Daemon& operator=(const Daemon&) = delete;
    static Daemon& instance() { static Daemon daemon; return daemon; }
    int start(const fs::path& cfg) {
        config=fs::canonical(cfg); pidfile=config.string()+".pid"; lockfile=config.string()+".lock";
        instancefile=config.string()+".instance.lock"; statefile=config.string()+".state"; identityfile=config.string()+".pid.start";
        events=read_config(config);
        if (const char* value=std::getenv("REMINDER_POLL_SECONDS")) { int i=std::stoi(value); if(i>0 && i<=10) interval=i; }
        int lock=open(lockfile.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);
        if(lock<0 || flock(lock,LOCK_EX)<0) throw std::runtime_error("cannot lock startup");
        int instance=open(instancefile.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);
        if(instance<0) throw std::runtime_error("cannot open instance lock");
        pid_t recorded=0; std::string recorded_start;
        {std::ifstream in(pidfile); in>>recorded;}
        {std::ifstream in(identityfile); in>>recorded_start;}
        pid_t previous=lock_owner(instance);
        if (!previous && recorded>1) {
            const auto exe=executable(recorded);
            const auto start=process_start(recorded);
            if (!exe.empty() && exe==executable(getpid()) && !start.empty() &&
                (recorded_start.empty() || recorded_start==start)) previous=recorded;
        }
        if(previous>1) {
            const auto start=process_start(previous);
            if(!start.empty()) {
                if(kill(previous,SIGTERM)<0 && errno!=ESRCH) throw std::runtime_error("cannot terminate previous instance");
                for(int i=0;i<240 && process_start(previous)==start;++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if(process_start(previous)==start) throw std::runtime_error("previous instance did not exit");
            }
        }
        if(lock_owner(instance)!=0) throw std::runtime_error("instance lock is still held");
        int ready[2]; if(pipe(ready)<0) throw std::runtime_error("pipe failed");
        pid_t child=fork(); if(child<0) throw std::runtime_error("fork failed");
        if(child>0) {
            close(ready[1]); char state=0; ssize_t got;
            do { got=read(ready[0],&state,1); } while(got<0 && errno==EINTR);
            close(ready[0]); close(lock); close(instance);
            if(got!=1 || state!='1') { std::cerr<<"daemon startup failed\n"; return 1; }
            std::cout<<"daemon started: "<<child<<'\n'; return 0;
        }
        close(ready[0]);
        openlog("shilov-reminder",LOG_PID,LOG_DAEMON);
        bool owns_instance=false;
        try {
            auto lifetime=instance_lock();
            if(fcntl(instance,F_SETLK,&lifetime)<0) throw std::runtime_error("cannot acquire instance lock");
            owns_instance=true;
            if(setsid()<0 || chdir("/")<0) throw std::runtime_error("daemonization failed");
            umask(077);
            int fd=open("/dev/null",O_RDWR); if(fd<0) throw std::runtime_error("cannot open /dev/null");
            for(int i=0;i<3;++i) if(dup2(fd,i)<0) throw std::runtime_error("dup2 failed");
            if(fd>2) close(fd);
            install_signals();
            load_state();
            {std::ofstream out(identityfile); out<<process_start(getpid())<<'\n'; if(!out) throw std::runtime_error("cannot write process identity");}
            {std::ofstream out(pidfile); out<<getpid()<<'\n'; if(!out) throw std::runtime_error("cannot write PID");}
            syslog(LOG_INFO,"daemon started; config=%s",config.c_str());
            char state='1'; if(write(ready[1],&state,1)!=1) throw std::runtime_error("startup notification failed");
            close(ready[1]); close(lock);
            loop(); _exit(0);
        } catch(const std::exception& e) {
            syslog(LOG_ERR,"%s",e.what());
            std::error_code ec; if(owns_instance) { fs::remove(pidfile,ec); fs::remove(identityfile,ec); } close(ready[1]); close(lock); close(instance); closelog(); _exit(1);
        }
    }
};
int main(int argc,char** argv) {
    try {
        if(argc>2) {std::cerr<<"Usage: "<<argv[0]<<" [config]\n"; return 2;}
        return Daemon::instance().start(argc==2 ? argv[1] : "reminder.conf");
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
