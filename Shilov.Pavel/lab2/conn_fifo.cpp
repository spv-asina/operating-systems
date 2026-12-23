#include "common.hpp"
class Fifo final:public Conn {
    std::string a,b;int in=-1,out=-1;bool host,created_a=false,created_b=false;
public:
    Fifo(pid_t pid,bool h):a(path_for(pid)+"_h2c.fifo"),b(path_for(pid)+"_c2h.fifo"),host(h){try{
        if(host){check(mkfifo(a.c_str(),0600)==0,"mkfifo");created_a=true;check(mkfifo(b.c_str(),0600)==0,"mkfifo");created_b=true;}
        in=open((host?b:a).c_str(),O_RDWR|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);check(in>=0,"open input FIFO");out=open((host?a:b).c_str(),O_RDWR|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);check(out>=0,"open output FIFO");struct stat st{};check(fstat(in,&st)==0&&S_ISFIFO(st.st_mode)&&st.st_uid==getuid(),"invalid FIFO");check(fstat(out,&st)==0&&S_ISFIFO(st.st_mode)&&st.st_uid==getuid(),"invalid FIFO");
    }catch(...){cleanup();throw;}}
    void cleanup(){if(in>=0)close(in);if(out>=0)close(out);if(created_a)unlink(a.c_str());if(created_b)unlink(b.c_str());}
    ~Fifo() override{cleanup();}
    void Read(void* buf,size_t n) override{wait_fd(in,POLLIN);ssize_t r;do{r=read(in,buf,n);}while(r<0&&errno==EINTR);check(r==static_cast<ssize_t>(n),"FIFO read");}
    void Write(const void* buf,size_t n) override{wait_fd(out,POLLOUT);ssize_t r;do{r=write(out,buf,n);}while(r<0&&errno==EINTR);check(r==static_cast<ssize_t>(n),"FIFO write");}
};
std::unique_ptr<Conn> make_conn(pid_t pid,bool host){return std::make_unique<Fifo>(pid,host);}
