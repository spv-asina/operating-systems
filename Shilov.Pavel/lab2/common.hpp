#pragma once
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <memory>
#include <vector>
#include <poll.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

inline constexpr int timeout_ms=5000;
inline void check(bool ok,const std::string& msg){if(!ok)throw std::runtime_error(msg+": "+std::strerror(errno));}
inline std::string id_for(pid_t pid){return "/shilov_os_"+std::to_string(getuid())+"_"+std::to_string(pid);}
inline std::string path_for(pid_t pid){return "/tmp"+id_for(pid);}
inline timespec deadline(){timespec t{};clock_gettime(CLOCK_REALTIME,&t);t.tv_sec+=5;return t;}
inline void wait_fd(int fd,short events){pollfd p{fd,events,0};int n;do{n=poll(&p,1,timeout_ms);}while(n<0&&errno==EINTR);if(n==0)throw std::runtime_error("IPC timeout");check(n>0,"poll");if(!(p.revents&events))throw std::runtime_error("IPC endpoint closed");}
struct Message {
    uint32_t type=0;
    uint32_t length=0;
    uint64_t sent_ns=0;
    uint64_t sequence=0;
    uint32_t sender=0;
    char text[1000]{};
};
static_assert(sizeof(Message)<=4096);
inline Message make_message(uint32_t type,const std::string& s){if(s.size()>sizeof(Message::text))throw std::runtime_error("message too long (1000 bytes)");Message m{};m.type=type;m.length=s.size();std::memcpy(m.text,s.data(),s.size());return m;}
inline std::string content(const Message& m){if(m.length>sizeof(m.text)||m.type<1||m.type>4)throw std::runtime_error("invalid message");return std::string(m.text,m.length);}
class SessionLock {
    std::string path;int fd=-1;bool host;
public:
    SessionLock(pid_t pid,bool h):path(path_for(pid)+".lock"),host(h){
        fd=open(path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW|(host?(O_CREAT|O_EXCL):0),0600);
        check(fd>=0,"session lock open");
        try{struct stat st{};check(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==getuid(),"invalid session lock");
            if(!host){struct flock lock{};lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;if(fcntl(fd,F_SETLK,&lock)<0)throw std::runtime_error("session already has a client");}
        }catch(...){close(fd);if(host)unlink(path.c_str());throw;}
    }
    ~SessionLock(){if(fd>=0)close(fd);if(host)unlink(path.c_str());}
    SessionLock(const SessionLock&)=delete;SessionLock& operator=(const SessionLock&)=delete;
    bool owns(pid_t pid)const{struct flock lock{};lock.l_type=F_WRLCK;lock.l_whence=SEEK_SET;return fcntl(fd,F_GETLK,&lock)==0&&lock.l_type!=F_UNLCK&&lock.l_pid==pid;}
};
inline void validate_user_text(const std::string& s){if(s.empty()||s.size()>950)throw std::runtime_error("message must contain 1..950 bytes");}
class Conn {public:virtual ~Conn()=default;virtual void connect_peer(){};virtual void Read(void*,size_t)=0;virtual void Write(const void*,size_t)=0;};
std::unique_ptr<Conn> make_conn(pid_t,bool);
class Sem {
    std::string name;sem_t* handle=SEM_FAILED;bool owner=false;
public:
    Sem(std::string n,bool create,unsigned value):name(std::move(n)),owner(create){handle=create?sem_open(name.c_str(),O_CREAT|O_EXCL,0600,value):sem_open(name.c_str(),0);check(handle!=SEM_FAILED,"sem_open "+name);}
    ~Sem(){if(handle!=SEM_FAILED)sem_close(handle);if(owner)sem_unlink(name.c_str());}
    Sem(const Sem&)=delete;Sem& operator=(const Sem&)=delete;
    bool try_wait(){while(sem_trywait(handle)<0){if(errno==EINTR)continue;if(errno==EAGAIN)return false;check(false,"sem_trywait");}return true;}
    void wait(){auto t=deadline();int r;do{r=sem_timedwait(handle,&t);}while(r<0&&errno==EINTR);check(r==0,"sem_timedwait");}
    void post(){check(sem_post(handle)==0,"sem_post");}
};
class Channel {
    std::unique_ptr<Conn> conn;Sem hs,hd,cs,cd;bool host;
public:
    Channel(pid_t id,bool is_host):conn(make_conn(id,is_host)),hs(id_for(id)+"_hs",is_host,1),hd(id_for(id)+"_hd",is_host,0),cs(id_for(id)+"_cs",is_host,1),cd(id_for(id)+"_cd",is_host,0),host(is_host){}
    void connect_peer(){conn->connect_peer();}
    void send(const Message& m){auto& space=host?hs:cs;auto& data=host?hd:cd;space.wait();try{conn->Write(&m,sizeof(m));}catch(...){space.post();throw;}data.post();}
    bool receive(Message& m){auto& space=host?cs:hs;auto& data=host?cd:hd;if(!data.try_wait())return false;try{conn->Read(&m,sizeof(m));}catch(...){space.post();throw;}space.post();return true;}
};
inline volatile sig_atomic_t stopping=0;
inline void stop_handler(int){stopping=1;}
inline void setup_stop(){struct sigaction a{};a.sa_handler=stop_handler;sigemptyset(&a.sa_mask);check(sigaction(SIGTERM,&a,nullptr)==0,"sigaction");check(sigaction(SIGINT,&a,nullptr)==0,"sigaction");signal(SIGPIPE,SIG_IGN);}
inline std::string line_for(const std::string& sender,uint32_t kind,const std::string& text){return sender+(kind==2?" [private]: ":": ")+text;}

// CLOCK_MONOTONIC is shared by the independent processes on this Linux host.
Message stamp_message(uint32_t type,const std::string& text,uint32_t sender,uint64_t sequence);
Message forward_message(const Message& source,const std::string& line);
class ChatHistory {
    std::vector<Message> messages;
public:
    bool insert(const Message& m);
    std::string render() const;
};
void print_chat(const std::string& line,const std::string& history,bool reordered);
