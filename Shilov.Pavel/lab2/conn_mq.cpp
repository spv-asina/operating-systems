#include "common.hpp"
#include <mqueue.h>
class Mq final:public Conn {
    std::string a,b; mqd_t in=static_cast<mqd_t>(-1),out=static_cast<mqd_t>(-1);bool host;
public:
    Mq(pid_t pid,bool h):a(id_for(pid)+"_h2c"),b(id_for(pid)+"_c2h"),host(h){
        mq_attr attr{};attr.mq_maxmsg=4;attr.mq_msgsize=sizeof(Message);
        try{int flags=O_RDWR|(host?(O_CREAT|O_EXCL):0);in=mq_open((host?b:a).c_str(),flags,0600,&attr);check(in!=static_cast<mqd_t>(-1),"mq_open input");out=mq_open((host?a:b).c_str(),flags,0600,&attr);check(out!=static_cast<mqd_t>(-1),"mq_open output");}catch(...){cleanup();throw;}
    }
    void cleanup(){if(in!=static_cast<mqd_t>(-1)){mq_close(in);if(host)mq_unlink(b.c_str());}if(out!=static_cast<mqd_t>(-1)){mq_close(out);if(host)mq_unlink(a.c_str());}}
    ~Mq() override{cleanup();}
    void Read(void* buf,size_t n) override{auto t=deadline();ssize_t r;do{r=mq_timedreceive(in,static_cast<char*>(buf),n,nullptr,&t);}while(r<0&&errno==EINTR);check(r==static_cast<ssize_t>(n),"mq_receive");}
    void Write(const void* buf,size_t n) override{auto t=deadline();int r;do{r=mq_timedsend(out,static_cast<const char*>(buf),n,0,&t);}while(r<0&&errno==EINTR);check(r==0,"mq_send");}
};
std::unique_ptr<Conn> make_conn(pid_t pid,bool host){return std::make_unique<Mq>(pid,host);}
