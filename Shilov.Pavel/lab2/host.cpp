#include "common.hpp"
#include <iostream>
#include <functional>
#include <fstream>
#include <sstream>
#include <vector>
#ifdef WITH_QT
#include <QApplication>
#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QTimer>
#include <QCheckBox>
#endif
using Clock=std::chrono::steady_clock;
std::string process_start(pid_t pid){std::ifstream in("/proc/"+std::to_string(pid)+"/stat");std::string s;std::getline(in,s);auto pos=s.rfind(')');if(pos==std::string::npos)return {};std::istringstream ss(s.substr(pos+2));std::string part;for(int i=3;i<=22;++i){if(!(ss>>part))return {};}return part;}
class Host {
    SessionLock session;Channel channel;sigset_t mask{};pid_t peer=0;std::string identity;Clock::time_point last;int idle=60;bool finished=false;
    std::function<void(const std::string&)> display;
    std::function<void(const std::string&,const std::string&,bool)> display_chat;
    ChatHistory history;
    uint64_t sequence=0;
    void publish(const Message& m) {
        bool reordered=history.insert(m);
        display_chat(content(m),history.render(),reordered);
    }
public:
    Host(std::function<void(const std::string&)> d,
         std::function<void(const std::string&,const std::string&,bool)> chat)
        :session(getpid(),true),channel(getpid(),true),display(std::move(d)),display_chat(std::move(chat)){
        sigemptyset(&mask);sigaddset(&mask,SIGUSR1);if(const char* x=getenv("CHAT_TEST_IDLE_SECONDS")){int v=std::stoi(x);if(v>0&&v<=60)idle=v;}
        display("READY pid="+std::to_string(getpid())+"; waiting for client");
    }
    bool connected()const{return peer>0&&!finished;}
    bool done()const{return finished;}
    void tick(){if(finished)return;if(!peer){timespec t{};siginfo_t info{};int sig=sigtimedwait(&mask,&info,&t);if(sig==SIGUSR1&&info.si_uid==getuid()&&info.si_pid>1&&info.si_pid!=getpid()&&session.owns(info.si_pid)){
            auto start=process_start(info.si_pid);if(start.empty())return;channel.connect_peer();peer=info.si_pid;identity=start;last=Clock::now();display("Client connected: "+std::to_string(peer));channel.send(make_message(3,"Connected"));
        }else if(sig<0&&errno!=EAGAIN&&errno!=EINTR)check(false,"sigtimedwait");return;}
        Message m;while(channel.receive(m)){
            auto s=content(m);if(m.type==4){display("Client disconnected");finished=true;return;}if(m.type!=1&&m.type!=2)throw std::runtime_error("unexpected client message");validate_user_text(s);last=Clock::now();if(m.sender!=2 || !m.sent_ns || !m.sequence)throw std::runtime_error("invalid client timestamp");auto chat=forward_message(m,line_for("Client",m.type,s));publish(chat);channel.send(chat);
        }
        if(process_start(peer)!=identity){display("Client process exited");finished=true;return;}
        if(Clock::now()-last>=std::chrono::seconds(idle)){
            if(session.owns(peer)&&process_start(peer)==identity)kill(peer,SIGKILL);
            display("Client disconnected: inactivity timeout");finished=true;
        }
    }
    void send(std::string s,bool priv){validate_user_text(s);if(!connected())throw std::runtime_error("no connected client");auto sent=stamp_message(priv?2:1,s,1,++sequence);auto chat=forward_message(sent,line_for("Host",sent.type,s));try{channel.send(chat);}catch(...){finished=true;throw;}publish(chat);}
    void quit(){if(connected()){try{channel.send(make_message(4,"Host disconnected"));}catch(...){}}finished=true;}
};
void block_handshake(){sigset_t set;sigemptyset(&set);sigaddset(&set,SIGUSR1);check(sigprocmask(SIG_BLOCK,&set,nullptr)==0,"sigprocmask");}
int headless(){Host host([](const std::string& s){std::cout<<s<<std::endl;},print_chat);bool input=true;while(!stopping&&!host.done()){
    host.tick();pollfd p{STDIN_FILENO,POLLIN,0};if(input&&poll(&p,1,20)>0&&(p.revents&(POLLIN|POLLHUP))){std::string line;if(!std::getline(std::cin,line)){input=false;}else if(line=="/q"){host.quit();}else if(!line.empty()){try{bool priv=line.rfind("/p ",0)==0;host.send(priv?line.substr(3):line,priv);}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;}}}else usleep(10000);
}host.quit();return 0;}
int main(int argc,char** argv){try{setup_stop();block_handshake();if(argc>1&&std::string(argv[1])=="--headless")return headless();
#ifdef WITH_QT
    QApplication app(argc,argv);QWidget window;window.setWindowTitle("Local IPC chat - Host");auto* box=new QVBoxLayout(&window);auto* status=new QLabel;auto* log=new QPlainTextEdit;log->setReadOnly(true);auto* row=new QHBoxLayout;auto* edit=new QLineEdit;auto* priv=new QCheckBox("Private");auto* send=new QPushButton("Send");row->addWidget(edit);row->addWidget(priv);row->addWidget(send);box->addWidget(status);box->addWidget(log);box->addLayout(row);Host host([&](const std::string& s){status->setText(QString::fromStdString(s));std::cout<<s<<std::endl;},
        [&](const std::string& line,const std::string& history,bool reordered){
            log->setPlainText(QString::fromStdString(history));
            log->moveCursor(QTextCursor::End);
            print_chat(line,history,reordered);
        });
    auto submit=[&](){try{if(!edit->text().isEmpty()){host.send(edit->text().toStdString(),priv->isChecked());edit->clear();}}catch(const std::exception& e){log->appendPlainText(QString::fromUtf8(e.what()));}};QObject::connect(send,&QPushButton::clicked,&window,submit);QObject::connect(edit,&QLineEdit::returnPressed,&window,submit);QTimer timer;QObject::connect(&timer,&QTimer::timeout,&window,[&](){try{if(stopping){host.quit();app.quit();return;}host.tick();send->setEnabled(host.connected());if(host.done())timer.stop();}catch(const std::exception& e){log->appendPlainText(QString::fromUtf8(e.what()));host.quit();timer.stop();}});timer.start(20);send->setEnabled(false);window.resize(650,420);window.show();int rc=app.exec();host.quit();return rc;
#else
    std::cerr<<"Qt GUI not compiled; use --headless for tests or build with Qt Widgets\n";return 2;
#endif
}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}}
