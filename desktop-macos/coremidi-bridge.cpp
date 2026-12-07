#include <algorithm>
// Native MIDI 1.0 bridge. stdin: hex message per line; stdout: timestamp and hex.
#include <CoreMIDI/CoreMIDI.h>
#include <CoreAudio/HostTime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include <iostream>

static std::mutex outputLock;
static void check(OSStatus s, const char* what) {
    if (s) { fprintf(stderr, "%s: %d\n", what, (int)s); exit(1); }
}
static std::string name(MIDIEndpointRef ep) {
    CFStringRef s = nullptr;
    MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &s);
    char buf[1024] = {};
    if (s) { CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8); CFRelease(s); }
    return buf;
}
static bool online(MIDIEndpointRef ep) {
    SInt32 offline=0;
    return ep && (!MIDIObjectGetIntegerProperty(ep,kMIDIPropertyOffline,&offline) ? !offline : true);
}
static void receive(const MIDIPacketList* list, void*, void*) {
    std::lock_guard<std::mutex> guard(outputLock);
    const MIDIPacket* p = &list->packet[0];
    for (UInt32 i=0; i<list->numPackets; ++i) {
        auto ns = AudioConvertHostTimeToNanos(p->timeStamp ? p->timeStamp : AudioGetCurrentHostTime());
        printf("%llu ", (unsigned long long)ns);
        for (UInt16 j=0; j<p->length; ++j) printf("%02x", p->data[j]);
        putchar('\n');
        p = MIDIPacketNext(p);
    }
    fflush(stdout);
}
int main(int argc, char** argv) {
    // Initialize CoreMIDI before querying endpoints, including short-lived list processes.
    MIDIClientRef client = 0;
    check(MIDIClientCreate(CFSTR("MCL Desktop"),nullptr,nullptr,&client),"MIDIClientCreate");
    if (argc==2 && !strcmp(argv[1],"--list-ids")) {
        for (int direction=0;direction<2;++direction) {
            auto count=direction?MIDIGetNumberOfDestinations():MIDIGetNumberOfSources();
            for(ItemCount i=0;i<count;++i) {
                auto ep=direction?MIDIGetDestination(i):MIDIGetSource(i);
                SInt32 uid=0;
                if(!online(ep) || MIDIObjectGetIntegerProperty(ep,kMIDIPropertyUniqueID,&uid)) continue;
                printf("%s %d ",direction?"OUT":"IN",(int)uid);
                for(unsigned char c:name(ep)) printf("%02x",c);
                putchar('\n');
            }
        }
        MIDIClientDispose(client);
        return 0;
    }
    if (argc==2 && !strcmp(argv[1],"--list")) {
        for (ItemCount i=0;i<MIDIGetNumberOfSources();++i)
            printf("IN  %lu  %s\n",(unsigned long)i,name(MIDIGetSource(i)).c_str());
        for (ItemCount i=0;i<MIDIGetNumberOfDestinations();++i)
            printf("OUT %lu  %s\n",(unsigned long)i,name(MIDIGetDestination(i)).c_str());
        MIDIClientDispose(client);
        return 0;
    }
    bool byId=argc==4 && !strcmp(argv[1],"--uid");
    if (argc!=3 && !byId) { fprintf(stderr,"usage: coremidi-bridge INPUT_INDEX OUTPUT_INDEX\n"); return 1; }
    auto resolve=[](const char* arg,bool output,bool uid)->MIDIEndpointRef {
        if(uid && !strcmp(arg,"none")) return 0;
        char* end=nullptr;
        long long value=strtoll(arg,&end,10);
        if(!end || end==arg || *end) { fprintf(stderr,"Invalid endpoint argument\n"); exit(1); }
        auto count=output?MIDIGetNumberOfDestinations():MIDIGetNumberOfSources();
        for(ItemCount i=0;i<count;++i) {
            auto ep=output?MIDIGetDestination(i):MIDIGetSource(i);
            SInt32 actual=0;
            if(online(ep) && (uid ? (!MIDIObjectGetIntegerProperty(ep,kMIDIPropertyUniqueID,&actual) && actual==value) : value==(long long)i)) return ep;
        }
        fprintf(stderr,"MIDI endpoint unavailable: %s\n",arg);exit(1);
    };
    auto source=resolve(argv[1+byId],false,byId);
    auto dest=resolve(argv[2+byId],true,byId);
    MIDIPortRef input=0, output=0;
    if(source){
        check(MIDIInputPortCreate(client,CFSTR("MCL input"),receive,nullptr,&input),"MIDIInputPortCreate");
        check(MIDIPortConnectSource(input,source,nullptr),"MIDIPortConnectSource");
    }
    if(dest)check(MIDIOutputPortCreate(client,CFSTR("MCL output"),&output),"MIDIOutputPortCreate");
    fprintf(stderr,"CoreMIDI connected: %s -> MCL -> %s\n",source?name(source).c_str():"None",dest?name(dest).c_str():"None");
    puts("READY"); fflush(stdout);
    for (std::string line; std::getline(std::cin,line);) {
        if (!dest || line.empty() || line.size()%2 || line.size()>2097152 || line.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos) continue;
        std::vector<Byte> bytes;
        for (size_t i=0;i<line.size();i+=2) bytes.push_back((Byte)strtoul(line.substr(i,2).c_str(),nullptr,16));
        // CoreMIDI accepts consecutive fragments of a SysEx stream.
        for (size_t pos=0;pos<bytes.size();) {
            alignas(MIDIPacketList) unsigned char storage[8192];
            auto list=reinterpret_cast<MIDIPacketList*>(storage);
            auto packet=MIDIPacketListInit(list);
            auto n=std::min<size_t>(bytes.size()-pos, 4096);
            if (!MIDIPacketListAdd(list,sizeof(storage),packet,0,n,bytes.data()+pos)) { fprintf(stderr,"MIDI packet too large\n"); break; }
            auto status=MIDISend(output,dest,list);
            if(status) { fprintf(stderr,"MIDISend: %d\n",(int)status); MIDIClientDispose(client); return 1; }
            pos+=n;
        }
    }
    MIDIClientDispose(client);
}
