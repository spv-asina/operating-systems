#include "common.hpp"
#include <algorithm>
#include <iostream>
#include <tuple>

Message stamp_message(uint32_t type,const std::string& text,uint32_t sender,uint64_t sequence) {
    auto m=make_message(type,text);
    timespec t{};
    check(clock_gettime(CLOCK_MONOTONIC,&t)==0,"clock_gettime");
    m.sent_ns=static_cast<uint64_t>(t.tv_sec)*1000000000ULL+static_cast<uint64_t>(t.tv_nsec);
    m.sender=sender;
    m.sequence=sequence;
    return m;
}
Message forward_message(const Message& source,const std::string& line) {
    auto m=make_message(3,line);
    m.sent_ns=source.sent_ns;
    m.sender=source.sender;
    m.sequence=source.sequence;
    return m;
}
bool ChatHistory::insert(const Message& m) {
    if(m.type!=3 || !m.sent_ns || (m.sender!=1 && m.sender!=2) || !m.sequence)
        throw std::runtime_error("invalid chat timestamp or sender");
    const auto key=[](const Message& x){return std::make_tuple(x.sent_ns,x.sender,x.sequence);};
    auto pos=std::upper_bound(messages.begin(),messages.end(),m,
        [&](const Message& a,const Message& b){return key(a)<key(b);});
    const bool reordered=pos!=messages.end();
    messages.insert(pos,m);
    return reordered;
}
std::string ChatHistory::render() const {
    std::string result;
    for(const auto& m:messages){if(!result.empty())result+='\n';result+=content(m);}
    return result;
}
void print_chat(const std::string& line,const std::string& history,bool reordered) {
    if(!reordered){std::cout<<line<<std::endl;return;}
    if(isatty(STDOUT_FILENO))std::cout<<"\033[2J\033[H";
    std::cout<<"Chat history (chronological):\n"<<history<<"\nEnd of history"<<std::endl;
}
