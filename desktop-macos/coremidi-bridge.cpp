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
                if(MIDIObjectGetIntegerProperty(ep,kMIDIPropertyUniqueID,&uid)) continue;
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
    char *a=nullptr,*b=nullptr;
    auto in=strtoul(argv[1+byId],&a,10), out=strtoul(argv[2+byId],&b,10);
    if(byId && !*a && !*b) {
        auto find=[](bool output,SInt32 uid)->ItemCount {
            auto count=output?MIDIGetNumberOfDestinations():MIDIGetNumberOfSources();
            for(ItemCount i=0;i<count;++i) {
                SInt32 actual=0;
                if(!MIDIObjectGetIntegerProperty(output?MIDIGetDestination(i):MIDIGetSource(i),kMIDIPropertyUniqueID,&actual) && actual==uid) return i;
            }
            return count;
        };
        in=find(false,(SInt32)in);out=find(true,(SInt32)out);
    }
    if (*a || *b || in>=MIDIGetNumberOfSources() || out>=MIDIGetNumberOfDestinations()) {
        fprintf(stderr,"Invalid MIDI endpoint index\n"); return 1;
    }
    MIDIPortRef input, output;
    check(MIDIInputPortCreate(client,CFSTR("MCL input"),receive,nullptr,&input),"MIDIInputPortCreate");
    check(MIDIOutputPortCreate(client,CFSTR("MCL output"),&output),"MIDIOutputPortCreate");
    check(MIDIPortConnectSource(input,MIDIGetSource(in),nullptr),"MIDIPortConnectSource");
    auto dest=MIDIGetDestination(out);
    fprintf(stderr,"CoreMIDI connected: %s -> MCL -> %s\n",name(MIDIGetSource(in)).c_str(),name(dest).c_str());
    for (std::string line; std::getline(std::cin,line);) {
        if (line.empty() || line.size()%2 || line.size()>2097152 || line.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos) continue;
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
            if(status) { fprintf(stderr,"MIDISend: %d\n",(int)status); break; }
            pos+=n;
        }
    }
    MIDIClientDispose(client);
}
