#include "structures.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
using Clock=std::chrono::steady_clock;
using Seconds=std::chrono::duration<double>;

struct Result {std::vector<double> writers,readers;bool valid=true;};
struct Options {int threads=0,items=10000,repeats=3;bool selftest=false;};
int cpu_count(){cpu_set_t cpus;CPU_ZERO(&cpus);if(sched_getaffinity(0,sizeof(cpus),&cpus)==0)return std::max(1,CPU_COUNT(&cpus));return static_cast<int>(std::max(1L,sysconf(_SC_NPROCESSORS_ONLN)));}
void require(bool ok,const std::string& msg){if(!ok)throw std::runtime_error(msg);}
void yield_after(Clock::time_point& waiting){if(Clock::now()-waiting>=std::chrono::seconds(1)){
#if defined(__GLIBC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    pthread_yield();
#pragma GCC diagnostic pop
#else
    sched_yield();
#endif
    waiting=Clock::now();}}

template<class Structure> struct Shared {
    Structure data;
    std::vector<unsigned> seen;
    const int items,writers,readers;
    int done=0,failed=0,start=0,abort_run=0;
    Shared(int n,int w,int r):data(static_cast<std::size_t>(n)),seen(static_cast<std::size_t>(n),0),items(n),writers(w),readers(r){}
    void record(int value){if(value<0||value>=items){__atomic_store_n(&failed,1,__ATOMIC_RELAXED);return;}__atomic_fetch_add(&seen[static_cast<std::size_t>(value)],1U,__ATOMIC_RELAXED);}
};

template<class Structure> struct Task {
    Shared<Structure>* shared;
    bool writer;
    int index;
    double elapsed=0;
    static void* run(void* arg){
        auto& self=*static_cast<Task*>(arg);auto& s=*self.shared;
        while(!__atomic_load_n(&s.start,__ATOMIC_ACQUIRE))sched_yield();
        if(__atomic_load_n(&s.abort_run,__ATOMIC_ACQUIRE))return nullptr;
        auto begin=Clock::now();auto waiting=begin;
        if(self.writer){
            const int first=static_cast<int>(static_cast<long long>(s.items)*self.index/s.writers);
            const int last=static_cast<int>(static_cast<long long>(s.items)*(self.index+1)/s.writers);
            for(int i=first;i<last;++i){if(!s.data.put(i)){__atomic_store_n(&s.failed,1,__ATOMIC_RELAXED);break;}}
            __atomic_fetch_add(&s.done,1,__ATOMIC_ACQ_REL);
        }else{
            while(true){
                int value;
                if(s.data.take(value)){s.record(value);waiting=Clock::now();continue;}
                if(__atomic_load_n(&s.done,__ATOMIC_ACQUIRE)==s.writers && s.data.empty())break;
                yield_after(waiting);
            }
        }
        self.elapsed=Seconds(Clock::now()-begin).count();return nullptr;
    }
};

template<class Structure> Result scenario(int items,int writers,int readers){
    Shared<Structure> s(items,writers,readers);
    if(writers==0){for(int i=0;i<items;++i)require(s.data.put(i),"initial fill failed");}
    std::vector<Task<Structure>> tasks;
    for(int w=0;w<writers;++w)tasks.push_back({&s,true,w,0});
    for(int r=0;r<readers;++r)tasks.push_back({&s,false,r,0});
    std::vector<pthread_t> threads(tasks.size());
    std::size_t created=0;
    for(;created<tasks.size();++created){
        if(pthread_create(&threads[created],nullptr,Task<Structure>::run,&tasks[created])!=0){
            __atomic_store_n(&s.abort_run,1,__ATOMIC_RELEASE);
            __atomic_store_n(&s.start,1,__ATOMIC_RELEASE);
            for(std::size_t i=0;i<created;++i)pthread_join(threads[i],nullptr);
            throw std::runtime_error("pthread_create failed");
        }
    }
    __atomic_store_n(&s.start,1,__ATOMIC_RELEASE);
    for(auto& thread:threads)require(pthread_join(thread,nullptr)==0,"pthread_join failed");
    if(readers==0){int v;while(s.data.take(v))s.record(v);}
    Result result;result.valid=__atomic_load_n(&s.failed,__ATOMIC_RELAXED)==0&&s.data.empty()&&std::all_of(s.seen.begin(),s.seen.end(),[](unsigned n){return n==1;});
    for(const auto& task:tasks)(task.writer?result.writers:result.readers).push_back(task.elapsed*1000.0);
    return result;
}
struct Aggregate {std::vector<double> writers,readers;bool valid=true;};
template<class Structure> Aggregate benchmark(int n,int w,int r,int repeats){
    Aggregate a;a.writers.resize(w,0);a.readers.resize(r,0);
    for(int k=0;k<repeats;++k){auto res=scenario<Structure>(n,w,r);a.valid=a.valid&&res.valid;for(int i=0;i<w;++i)a.writers[i]+=res.writers[i]/repeats;for(int i=0;i<r;++i)a.readers[i]+=res.readers[i]/repeats;}
    return a;
}
void times(const std::vector<double>& values){if(values.empty()){std::cout<<"-";return;}std::cout<<"[";for(std::size_t i=0;i<values.size();++i){if(i)std::cout<<", ";std::cout<<values[i];}std::cout<<"]";}
void row(const std::string& name,int w,int r,const Aggregate& a){std::cout<<std::left<<std::setw(15)<<name<<std::right<<std::setw(4)<<w<<std::setw(4)<<r<<"  "<<(a.valid?"PASS":"FAIL")<<"   ";times(a.writers);std::cout<<"  ";times(a.readers);std::cout<<'\n';}
void semantic_tests(){
    SpscQueue q(3);int value=0;require(q.empty(),"queue initial empty");require(!q.dequeue(value),"queue empty read");require(q.enqueue(1)&&q.enqueue(2)&&q.enqueue(3),"queue fill");require(!q.enqueue(4),"queue full check");require(q.dequeue(value)&&value==1,"FIFO first");require(q.enqueue(4),"queue wrap");for(int i=2;i<=4;++i)require(q.dequeue(value)&&value==i,"FIFO order");require(q.empty(),"queue final empty");
    TreiberStack s(4);require(s.empty(),"stack initial empty");require(!s.pop(value),"stack empty read");require(s.push(1)&&s.push(2)&&s.push(3),"stack fill");require(s.pop(value)&&value==3,"LIFO first");require(s.push(4),"stack push after pop");for(int i:{4,2,1})require(s.pop(value)&&value==i,"LIFO order");require(s.empty(),"stack final empty");require(!s.push(5),"stack pool exhausted");
    std::cout<<"FIFO/LIFO and boundary tests: PASS\n";
}
Options parse(int argc,char** argv){Options o;for(int i=1;i<argc;++i){std::string arg=argv[i];if(arg=="--selftest"){o.selftest=true;continue;}if(i+1>=argc)throw std::runtime_error("missing argument: "+arg);int v=std::stoi(argv[++i]);if(arg=="--threads")o.threads=v;else if(arg=="--items")o.items=v;else if(arg=="--repeats")o.repeats=v;else throw std::runtime_error("unknown argument: "+arg);}if(o.threads==0)o.threads=cpu_count();require(o.threads>=1&&o.threads<=cpu_count(),"threads must fit CPU affinity");require(o.items>0&&o.items<=10000000&&o.repeats>0&&o.repeats<=100,"invalid items/repeats");return o;}
int main(int argc,char** argv){try{
    auto o=parse(argc,argv);semantic_tests();std::cout<<std::fixed<<std::setprecision(3)<<"Items="<<o.items<<", max threads="<<o.threads<<", repeats="<<o.repeats<<"; times in ms (average for each thread)\n";
    std::cout<<"Structure         W   R  Result   Writers (ms)  Readers (ms)\n";
    bool pass=true;auto testq=[&](int w,int r){auto a=benchmark<SpscQueue>(o.items,w,r,o.repeats);row("SPSC queue",w,r,a);pass&=a.valid;};auto tests=[&](int w,int r){auto a=benchmark<TreiberStack>(o.items,w,r,o.repeats);row("Treiber stack",w,r,a);pass&=a.valid;};
    testq(1,0);tests(1,0);testq(0,1);tests(0,1);
    if(o.threads>=2){testq(1,1);tests(1,1);}
    for(int k=2;k<=o.threads;++k){tests(k,0);tests(0,k);}
    for(int w=1;w<o.threads;++w)for(int r=1;r<=o.threads-w;++r)if(w!=1||r!=1)tests(w,r);
    std::cout<<(pass?"ALL TESTS PASSED":"TEST FAILURE")<<'\n';return pass?0:1;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
