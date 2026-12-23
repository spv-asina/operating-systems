#pragma once
#include <cstddef>
#include <vector>
#include <stdexcept>

static_assert(__atomic_always_lock_free(sizeof(std::size_t),nullptr),"lock-free size_t required");
static_assert(__atomic_always_lock_free(sizeof(void*),nullptr),"lock-free pointer required");

class SpscQueue {
    std::vector<int> ring;
    alignas(64) std::size_t head=0;
    alignas(64) std::size_t tail=0;
public:
    explicit SpscQueue(std::size_t capacity):ring(capacity+1){if(!capacity)throw std::invalid_argument("zero capacity");}
    SpscQueue(const SpscQueue&)=delete;
    SpscQueue& operator=(const SpscQueue&)=delete;
    bool enqueue(int value){
        const auto t=__atomic_load_n(&tail,__ATOMIC_RELAXED);
        const auto next=(t+1)%ring.size();
        if(next==__atomic_load_n(&head,__ATOMIC_ACQUIRE))return false;
        ring[t]=value;
        __atomic_store_n(&tail,next,__ATOMIC_RELEASE);
        return true;
    }
    bool dequeue(int& value){
        const auto h=__atomic_load_n(&head,__ATOMIC_RELAXED);
        if(h==__atomic_load_n(&tail,__ATOMIC_ACQUIRE))return false;
        value=ring[h];
        __atomic_store_n(&head,(h+1)%ring.size(),__ATOMIC_RELEASE);
        return true;
    }
    bool empty()const{return __atomic_load_n(&head,__ATOMIC_ACQUIRE)==__atomic_load_n(&tail,__ATOMIC_ACQUIRE);}
    bool put(int v){return enqueue(v);}
    bool take(int& v){return dequeue(v);}
};

class TreiberStack {
    struct Node { int value=0; Node* next=nullptr; };
    std::vector<Node> pool;
    alignas(64) std::size_t allocated=0;
    alignas(64) Node* top=nullptr;
public:
    explicit TreiberStack(std::size_t max_pushes):pool(max_pushes){if(!max_pushes)throw std::invalid_argument("zero capacity");}
    TreiberStack(const TreiberStack&)=delete;
    TreiberStack& operator=(const TreiberStack&)=delete;
    bool push(int value){
        const auto i=__atomic_fetch_add(&allocated,std::size_t{1},__ATOMIC_RELAXED);
        if(i>=pool.size())return false;
        Node* node=&pool[i];node->value=value;
        Node* old=__atomic_load_n(&top,__ATOMIC_ACQUIRE);
        do {node->next=old;}while(!__atomic_compare_exchange_n(&top,&old,node,true,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
        return true;
    }
    bool pop(int& value){
        Node* old=__atomic_load_n(&top,__ATOMIC_ACQUIRE);
        while(old){
            Node* next=old->next;
            if(__atomic_compare_exchange_n(&top,&old,next,true,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){value=old->value;return true;}
        }
        return false;
    }
    bool empty()const{return __atomic_load_n(&top,__ATOMIC_ACQUIRE)==nullptr;}
    bool put(int v){return push(v);}
    bool take(int& v){return pop(v);}
};
