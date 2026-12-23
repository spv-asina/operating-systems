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
    fs::path config, pidfile, lockfile;
    std::vector<Event> events;
    std::map<std::string,std::time_t> delivered;
    int interval = 10;
    Daemon() = default;
    static bool running(pid_t pid) {
        if (pid <= 1) return false;
        std::error_code ec;
        auto exe = fs::read_symlink("/proc/" + std::to_string(pid) + "/exe", ec);
        if (ec) return false;
        auto self = fs::read_symlink("/proc/self/exe", ec);
        return !ec && exe == self;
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
            notify(e); delivered[e.key] = due;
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
        std::error_code ec; fs::remove(pidfile,ec);
        closelog();
    }
public:
    Daemon(const Daemon&) = delete;
    Daemon& operator=(const Daemon&) = delete;
    static Daemon& instance() { static Daemon daemon; return daemon; }
    int start(const fs::path& cfg) {
        config=fs::canonical(cfg); pidfile=config.string()+".pid"; lockfile=config.string()+".lock";
        events=read_config(config);
        if (const char* value=std::getenv("REMINDER_POLL_SECONDS")) { int i=std::stoi(value); if(i>0 && i<=10) interval=i; }
        int lock=open(lockfile.c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);
        if(lock<0 || flock(lock,LOCK_EX)<0) throw std::runtime_error("cannot lock startup");
        pid_t previous=0;
        {std::ifstream in(pidfile); in>>previous;}
        if(running(previous)) {
            if(kill(previous,SIGTERM)<0 && errno!=ESRCH) throw std::runtime_error("cannot terminate previous instance");
            for(int i=0;i<100 && running(previous);++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if(running(previous)) throw std::runtime_error("previous instance did not exit");
        }
        int ready[2]; if(pipe(ready)<0) throw std::runtime_error("pipe failed");
        pid_t child=fork(); if(child<0) throw std::runtime_error("fork failed");
        if(child>0) {
            close(ready[1]); char state=0; ssize_t got;
            do { got=read(ready[0],&state,1); } while(got<0 && errno==EINTR);
            close(ready[0]); close(lock);
            if(got!=1 || state!='1') { std::cerr<<"daemon startup failed\n"; return 1; }
            std::cout<<"daemon started: "<<child<<'\n'; return 0;
        }
        close(ready[0]);
        openlog("shilov-reminder",LOG_PID,LOG_DAEMON);
        try {
            if(setsid()<0 || chdir("/")<0) throw std::runtime_error("daemonization failed");
            umask(077);
            int fd=open("/dev/null",O_RDWR); if(fd<0) throw std::runtime_error("cannot open /dev/null");
            for(int i=0;i<3;++i) if(dup2(fd,i)<0) throw std::runtime_error("dup2 failed");
            if(fd>2) close(fd);
            install_signals();
            {std::ofstream out(pidfile); out<<getpid()<<'\n'; if(!out) throw std::runtime_error("cannot write PID");}
            syslog(LOG_INFO,"daemon started; config=%s",config.c_str());
            char state='1'; if(write(ready[1],&state,1)!=1) throw std::runtime_error("startup notification failed");
            close(ready[1]); close(lock);
            loop(); _exit(0);
        } catch(const std::exception& e) {
            syslog(LOG_ERR,"%s",e.what());
            std::error_code ec; fs::remove(pidfile,ec); close(ready[1]); close(lock); closelog(); _exit(1);
        }
    }
};
int main(int argc,char** argv) {
    try {
        if(argc>2) {std::cerr<<"Usage: "<<argv[0]<<" [config]\n"; return 2;}
        return Daemon::instance().start(argc==2 ? argv[1] : "reminder.conf");
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
