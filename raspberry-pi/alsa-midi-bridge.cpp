// Linux raw MIDI bridge for the shared MCL host. No ALSA sequencing or
// message interpretation: preserve clock, transport, SysEx and running status.
#include <alsa/asoundlib.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <set>
#include <thread>
#include <atomic>
#include <stdexcept>

struct Endpoint { int32_t id; std::string device, name; bool input; };
static int32_t uid(const std::string& key) {
    uint32_t h=2166136261u;
    for(unsigned char c:key) { h^=c; h*=16777619u; }
    return int32_t(h & 0x7fffffffu);
}
static std::string hex(const unsigned char* b,size_t n) {
    static const char digits[]="0123456789abcdef";
    std::string s; s.reserve(n*2);
    for(size_t i=0;i<n;++i){s+=digits[b[i]>>4];s+=digits[b[i]&15];}
    return s;
}
static void check(int r,const char* what) {
    if(r<0) throw std::runtime_error(std::string(what)+": "+snd_strerror(r));
}
static std::vector<Endpoint> list() {
    std::vector<Endpoint> result;
    std::set<std::pair<bool,int32_t>> ids;
    int card=-1;
    while(snd_card_next(&card)>=0 && card>=0) {
        snd_ctl_t* ctl=nullptr;
        std::string ctlname="hw:"+std::to_string(card);
        if(snd_ctl_open(&ctl,ctlname.c_str(),0)<0) continue;
        snd_ctl_card_info_t* ci; snd_ctl_card_info_alloca(&ci);
        if(snd_ctl_card_info(ctl,ci)<0){snd_ctl_close(ctl);continue;}
        std::string cardid=snd_ctl_card_info_get_id(ci);
        std::string cardname=snd_ctl_card_info_get_name(ci);
        int dev=-1;
        while(snd_ctl_rawmidi_next_device(ctl,&dev)>=0 && dev>=0) {
            for(bool input:{true,false}) {
                snd_rawmidi_info_t* info; snd_rawmidi_info_alloca(&info);
                snd_rawmidi_info_set_device(info,dev);
                snd_rawmidi_info_set_subdevice(info,0);
                snd_rawmidi_info_set_stream(info,input?SND_RAWMIDI_STREAM_INPUT:SND_RAWMIDI_STREAM_OUTPUT);
                if(snd_ctl_rawmidi_info(ctl,info)<0)continue;
                unsigned count=snd_rawmidi_info_get_subdevices_count(info);
                for(unsigned sub=0;sub<count;++sub) {
                    snd_rawmidi_info_set_subdevice(info,sub);
                    if(snd_ctl_rawmidi_info(ctl,info)<0)continue;
                    std::string addr="hw:CARD="+cardid+",DEV="+std::to_string(dev)+",SUBDEV="+std::to_string(sub);
                    std::string name=cardname+" / "+snd_rawmidi_info_get_name(info);
                    const char* subname=snd_rawmidi_info_get_subdevice_name(info);
                    if(subname && *subname)name+=" / "+std::string(subname);
                    else if(count>1)name+=" / "+std::to_string(sub+1);
                    int32_t id=uid(addr+(input?":in":":out"));
                    if(!ids.insert({input,id}).second){snd_ctl_close(ctl);throw std::runtime_error("MIDI endpoint ID collision");}
                    result.push_back({id,addr,name,input});
                }
            }
        }
        snd_ctl_close(ctl);
    }
    return result;
}
static uint64_t stamp() {
    timespec t{};clock_gettime(CLOCK_MONOTONIC,&t);
    return uint64_t(t.tv_sec)*1000000000ull+uint64_t(t.tv_nsec);
}
static std::atomic<bool> done{false}, failed{false};
static std::string select(const std::vector<Endpoint>& ports,const std::string& id,bool input) {
    if(id=="none")return "";
    for(const auto& p:ports)if(p.input==input&&std::to_string(p.id)==id)return p.device;
    throw std::runtime_error("Selected MIDI endpoint unavailable: "+id);
}
static int nibble(char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
int main(int argc,char** argv) {
    signal(SIGPIPE,SIG_IGN);
    snd_rawmidi_t *in=nullptr,*out=nullptr;
    try {
        auto ports=list();
        if(argc==2&&std::string(argv[1])=="--list-ids"){
            for(const auto& p:ports)std::cout<<(p.input?"IN ":"OUT ")<<p.id<<" "<<hex(reinterpret_cast<const unsigned char*>(p.name.data()),p.name.size())<<"\n";
            return 0;
        }
        if(argc!=4||std::string(argv[1])!="--uid")throw std::runtime_error("Usage: --list-ids | --uid INPUT_ID OUTPUT_ID");
        auto i=select(ports,argv[2],true),o=select(ports,argv[3],false);
        if(i.empty()&&o.empty())throw std::runtime_error("No MIDI endpoint selected");
        if(!i.empty())check(snd_rawmidi_open(&in,nullptr,i.c_str(),SND_RAWMIDI_NONBLOCK),"open input");
        if(!o.empty())check(snd_rawmidi_open(nullptr,&out,o.c_str(),SND_RAWMIDI_NONBLOCK),"open output");
        if(in){
            snd_rawmidi_params_t* p;snd_rawmidi_params_alloca(&p);
            check(snd_rawmidi_params_current(in,p),"input params");
            check(snd_rawmidi_params_set_avail_min(in,p,1),"input avail_min");
            check(snd_rawmidi_params(in,p),"apply input params");
        }
        std::cout<<"READY"<<std::endl;
        std::thread reader([&]{
            if(!in)return;
            int n=snd_rawmidi_poll_descriptors_count(in);
            if(n<=0){failed=true;done=true;return;}
            std::vector<pollfd> fds(n);
            if(snd_rawmidi_poll_descriptors(in,fds.data(),n)<0){failed=true;done=true;return;}
            unsigned char b[4096];
            while(!done){
                int r=poll(fds.data(),fds.size(),50);
                if(r<0&&errno==EINTR)continue;
                if(r<0){failed=true;break;}
                if(!r)continue;
                unsigned short events=0;
                if(snd_rawmidi_poll_descriptors_revents(in,fds.data(),n,&events)<0||(events&(POLLERR|POLLHUP|POLLNVAL))){failed=true;break;}
                for(;;){
                    auto k=snd_rawmidi_read(in,b,sizeof b);
                    if(k==-EAGAIN||k==0)break;
                    if(k<0){failed=true;break;}
                    std::cout<<stamp()<<" "<<hex(b,k)<<std::endl;
                    if(!std::cout){failed=true;break;}
                }
                if(failed)break;
            }
            if(failed)done=true;
        });
        // stdin is newline-delimited complete MIDI messages from MidiStream.
        // Poll, rather than blocking on getline, so input disconnects can exit.
        std::string pending; char buf[8192];
        while(!done){
            pollfd fd{STDIN_FILENO,POLLIN,0};
            int r=poll(&fd,1,50);
            if(r<0&&errno==EINTR)continue;
            if(r<0){failed=true;break;}
            if(!r)continue;
            auto n=read(STDIN_FILENO,buf,sizeof buf);
            if(n==0)break;
            if(n<0){if(errno==EINTR)continue;failed=true;break;}
            pending.append(buf,n);
            if(pending.size()>262144){failed=true;break;}
            size_t end;
            while((end=pending.find('\n'))!=std::string::npos&&!done){
                auto line=pending.substr(0,end);pending.erase(0,end+1);
                if(!out)continue;
                if(line.size()%2){failed=true;done=true;break;}
                std::vector<unsigned char> bytes;
                for(size_t k=0;k<line.size();k+=2){
                    int a=nibble(line[k]),b=nibble(line[k+1]);
                    if(a<0||b<0){failed=true;done=true;break;}
                    bytes.push_back(static_cast<unsigned char>((a<<4)|b));
                }
                size_t pos=0;uint64_t deadline=stamp()+2000000000ull;
                while(pos<bytes.size()&&!done){
                    auto k=snd_rawmidi_write(out,bytes.data()+pos,bytes.size()-pos);
                    if(k>0)pos+=size_t(k);
                    else if(k==-EAGAIN||k==0){
                        if(stamp()>deadline){failed=true;done=true;break;}
                        usleep(1000);
                    }else{failed=true;done=true;break;}
                }
            }
        }
        done=true;reader.join();
        if(out){if(!failed){snd_rawmidi_nonblock(out,0);snd_rawmidi_drain(out);}snd_rawmidi_close(out);}
        if(in)snd_rawmidi_close(in);
        return failed?1:0;
    } catch(const std::exception& e){std::cerr<<e.what()<<"\n";if(in)snd_rawmidi_close(in);if(out)snd_rawmidi_close(out);return 1;}
}
