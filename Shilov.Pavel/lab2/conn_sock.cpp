#include "common.hpp"
#include <sys/socket.h>
#include <sys/un.h>
class Sock final:public Conn {
    std::string path;int listenfd=-1,fd=-1;bool owner=false;
public:
    Sock(pid_t pid,bool host):path(path_for(pid)+".sock"){try{
        int s=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);check(s>=0,"socket");fd=s;sockaddr_un addr{};addr.sun_family=AF_UNIX;check(path.size()<sizeof(addr.sun_path),"socket path too long");std::strcpy(addr.sun_path,path.c_str());
        if(host){check(bind(s,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0,"bind");owner=true;check(chmod(path.c_str(),0600)==0,"chmod");check(listen(s,1)==0,"listen");listenfd=s;fd=-1;}
        else{check(connect(s,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0,"connect");}
    }catch(...){cleanup();throw;}}
    void cleanup(){if(fd>=0)close(fd);if(listenfd>=0)close(listenfd);if(owner)unlink(path.c_str());}
    ~Sock() override{cleanup();}
    void connect_peer() override{if(listenfd>=0&&fd<0){wait_fd(listenfd,POLLIN);fd=accept4(listenfd,nullptr,nullptr,SOCK_CLOEXEC);check(fd>=0,"accept");}}
    void Read(void* buf,size_t n) override{wait_fd(fd,POLLIN);ssize_t r;do{r=recv(fd,buf,n,MSG_TRUNC);}while(r<0&&errno==EINTR);check(r==static_cast<ssize_t>(n),"socket recv");}
    void Write(const void* buf,size_t n) override{wait_fd(fd,POLLOUT);ssize_t r;do{r=send(fd,buf,n,MSG_NOSIGNAL);}while(r<0&&errno==EINTR);check(r==static_cast<ssize_t>(n),"socket send");}
};
std::unique_ptr<Conn> make_conn(pid_t pid,bool host){return std::make_unique<Sock>(pid,host);}
