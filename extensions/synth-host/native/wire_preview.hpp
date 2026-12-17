#pragma once
// Offline VST3 preview of an initialized, inactive instrument. No audio device
// or UI. State loading, class choice, and controller connections belong to caller.
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <new>
#include <sstream>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

#include "public.sdk/source/vst/hosting/parameterchanges.h"
namespace synth_preview127 {
using namespace Steinberg;
using namespace Steinberg::Vst;
using Frame = std::int64_t;
constexpr int32 kQuantum = 256;

inline int fail(int code, const char* what, long long detail=-1) noexcept {
    if (detail == -1) std::fprintf(stderr, "preview127[%d] %s\n", code, what);
    else std::fprintf(stderr, "preview127[%d] %s (%lld)\n", code, what, detail);
    return code;
}

struct Edge {
    Frame time;
    Frame length;
    int32 id;
    int16 pitch;
    int16 channel;
    int velocity; // zero for note off
};

struct Phrase {
    Frame frames{};
    Frame rate{};
    double tempo{};
    std::vector<Edge> edges;
    int32 peak{1};
};

inline int readPhrase(Phrase& p,const std::filesystem::path& dir) {
    std::ifstream in(dir/"phrase.tsv",std::ios::binary);
    std::string line;
    if (!std::getline(in,line)) return fail(70,"missing or empty phrase.tsv");
    std::istringstream s(line);
    s.imbue(std::locale::classic());
    std::string extra;
    auto gap=[&s](){ const auto c=s.peek(); return c==' ' || c=='\t'; };
    if (!(s>>p.rate) || !gap() || !(s>>p.frames) || !gap() || !(s>>p.tempo) || (s>>extra) ||
        p.rate <= 0 || p.frames <= 0 || !(p.tempo > 0.0) || !std::isfinite(p.tempo))
        return fail(70,"expected positive sample_rate, frames, bpm");
    Frame lineNo=1;
    int32 id=0;
    while (std::getline(in,line)) {
        ++lineNo;
        if (line.find_first_not_of(" \t\r\n")==std::string::npos) continue;
        Frame start=0, end=0;
        int key=0, vel=0, ch=0;
        s.clear(); s.str(line);
        if (!(s>>start) || !gap() || !(s>>end) || !gap() || !(s>>key) || !gap() ||
            !(s>>vel) || !gap() || !(s>>ch) || (s>>extra) || start<0 || end<=start ||
            key<0 || key>127 || vel<1 || vel>127 || ch<0 || ch>15)
            return fail(71,"bad start_frame end_frame pitch velocity channel at line",lineNo);
        if (start>=p.frames) continue; // note lies outside the requested excerpt
        if (id==(std::numeric_limits<int32>::max)()) return fail(86,"VST note ID overflow");
        ++id;
        if (end>p.frames) end=p.frames;
        p.edges.push_back({start,end-start,id,int16(key),int16(ch),vel});
        p.edges.push_back({end,0,id,int16(key),int16(ch),0});
    }
    if (in.bad()) return fail(70,"phrase.tsv read error");
    // Preserve chord order. Release the preceding instance before a same-frame retrigger.
    std::stable_sort(p.edges.begin(),p.edges.end(),[](const Edge& a,const Edge& b) {
        if (a.time!=b.time) return a.time<b.time;
        return (a.velocity!=0)<(b.velocity!=0);
    });
    for (size_t first=0,last=0;first<p.edges.size();first=last) {
        while (last<p.edges.size() && p.edges[last].time==p.edges[first].time) ++last;
        if (last-first>size_t((std::numeric_limits<int32>::max)())) return fail(86,"VST event count overflow");
        if (last-first>size_t(p.peak)) p.peak=int32(last-first);
    }
    return 0;
}

// The host offers a buffer for every declared bus (including disabled auxiliaries).
// Keep the plug-in's own layout. Never fold its secondary outputs into the preview.
struct BusPlan {
    std::vector<BusInfo> b;
    int32 main{-1};
    int scan(IComponent* comp, MediaType kind, BusDirection dir) {
        const int32 n=comp->getBusCount(kind,dir);
        if(n<0) return fail(73,"invalid bus count");
        b.resize(size_t(n));
        for(int32 i=0;i<n;++i) {
            auto& info=b[i];
            if(comp->getBusInfo(kind,dir,i,info)!=kResultOk || info.channelCount<0)
                return fail(73,"invalid bus description",i);
            if ((kind==kEvent || info.channelCount>0) &&
                (main<0 || (b[main].busType!=kMain && info.busType==kMain))) main=i;
        }
        return 0;
    }
};

inline bool okOrOptional(tresult result) {
    return result==kResultOk || result==kNotImplemented;
}
inline int activate(IComponent* comp, const BusPlan& plan, MediaType type, BusDirection dir) {
    for (int32 i=0;i<int32(plan.b.size());++i) {
        const bool enable=i==plan.main;
        const auto r=comp->activateBus(type,dir,i,enable);
        // A permanently active primary bus may not implement switching.
        if (enable && !okOrOptional(r) && !(plan.b[i].flags & BusInfo::kDefaultActive))
            return fail(75,"cannot activate primary bus",i);
    }
    return 0;
}

template<class T>
struct Storage {
    struct Bus {
        std::vector<T> pcm;
        std::vector<T*> channels;
    };
    std::vector<Bus> data;
    std::vector<AudioBusBuffers> view;
    explicit Storage(const BusPlan& plan):data(plan.b.size()),view(plan.b.size()) {
        for (size_t i=0;i<view.size();++i) {
            auto& buffers=data[i];
            auto& desc=view[i];
            desc.numChannels=plan.b[i].channelCount;
            buffers.channels.resize(size_t(desc.numChannels));
            buffers.pcm.resize(size_t(desc.numChannels)*kQuantum);
            for (int32 k=0;k<desc.numChannels;++k)
                buffers.channels[k]=buffers.pcm.data()+size_t(k)*kQuantum;
            if constexpr(std::is_same<T,Sample32>::value) desc.channelBuffers32=buffers.channels.data();
            else desc.channelBuffers64=buffers.channels.data();
        }
    }
    void clear(bool inputs) {
        for(size_t i=0;i<view.size();++i) {
            std::fill(data[i].pcm.begin(),data[i].pcm.end(),T{});
            const auto n=view[i].numChannels;
            view[i].silenceFlags=inputs ? (n>=64 ? ~uint64(0) : (uint64(1)<<n)-1) : uint64(0);
        }
    }
};

struct Active {
    IComponent* comp;
    IAudioProcessor* processor;
    bool activated{false};
    bool processing{false};
    int stop() noexcept {
        bool ok=true;
        if (processing) {
            processing=false;
            try {ok=okOrOptional(processor->setProcessing(false));} catch(...) {ok=false;}
        }
        if (activated) {
            activated=false;
            try {if(comp->setActive(false)!=kResultOk) ok=false;} catch(...) {ok=false;}
        }
        return ok?0:fail(87,"processor cleanup failed");
    }
    ~Active() {stop();}
};

struct Output {
    const std::filesystem::path part, dest;
    explicit Output(const std::filesystem::path& dir):part(dir/"preview.f32.part"),dest(dir/"preview.f32"){}
    std::ofstream stream;
    bool pending{false};
    int open() {
        stream.open(part,std::ios::binary|std::ios::trunc);
        if (!stream) return fail(81,"cannot create output");
        pending=true;
        return 0;
    }
    int commit() {
        stream.close();
        if (stream.fail()) return fail(82,"output close failed");
        std::error_code ec;
        std::filesystem::rename(part,dest,ec);
        if(ec) return fail(83,"cannot finalize output",ec.value());
        pending=false;
        return 0;
    }
    ~Output(){
        if(pending) {
            stream.close();
            std::error_code ec;
            std::filesystem::remove(part,ec);
        }
    }
};

inline bool append(EventList& list,const Edge& x,int32 bus,double qpf) {
    Event e{};
    e.busIndex=bus;
    e.sampleOffset=0; // A new block always begins exactly at this event.
    e.ppqPosition=double(x.time)*qpf;
    if (x.velocity) {
        e.type=Event::kNoteOnEvent;
        e.noteOn.channel=x.channel;
        e.noteOn.pitch=x.pitch;
        e.noteOn.velocity=float(x.velocity)/127.f;
        e.noteOn.noteId=x.id;
        e.noteOn.length=x.length<=(std::numeric_limits<int32>::max)()?int32(x.length):0;
    } else {
        e.type=Event::kNoteOffEvent;
        e.noteOff.channel=x.channel;
        e.noteOff.pitch=x.pitch;
        e.noteOff.velocity=0.f;
        e.noteOff.noteId=x.id;
    }
    return list.addEvent(e)==kResultOk;
}

struct Change {
    Frame at;
    ParamID id;
    double value;
};
struct Automation {
    std::vector<Change> v;
    int32 peak=0;
    int read(const std::filesystem::path& file,Frame frames) {
        if (!std::filesystem::exists(file)) return 0;
        std::ifstream input(file);
        std::string line,extra;
        int32 count=0;
        if(!input)return fail(91,"cannot read motion");
        while(std::getline(input,line)) {
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            if(line.find_first_not_of("\t \r\n")==std::string::npos)continue;
            Change c{};
            if(!(row>>c.at>>c.id>>c.value) || (row>>extra) || c.at<0 || c.at>=frames ||
               !std::isfinite(c.value) || c.value<0. || c.value>1.)return fail(91,"invalid motion");
            if(!v.empty()&&(c.at<v.back().at||(c.at==v.back().at&&c.id<=v.back().id)))
                return fail(91,"expected strictly ordered frame and ID");
            if(v.empty()||v.back().at!=c.at)count=0;
            if(count==(std::numeric_limits<int32>::max)())return fail(91,"motion queue overflow");
            if(++count>peak)peak=count;
            v.push_back(c);
        }
        return input.bad()?fail(91,"motion read error"):0;
    }
};
template<class T>
int render(IComponent* comp,IAudioProcessor* ap,const ProcessSetup& setup,const Phrase& p,const std::filesystem::path& dir) {
    BusPlan ins,outs,midi;
    int status=ins.scan(comp,kAudio,kInput);
    if (status==0) status=outs.scan(comp,kAudio,kOutput);
    if (status==0) status=midi.scan(comp,kEvent,kInput);
    if (status) return status;
    if (outs.main<0 || (midi.main<0 && !p.edges.empty())) return fail(73,"missing audio output or note input");
    if ((status=activate(comp,ins,kAudio,kInput)) ||
        (status=activate(comp,outs,kAudio,kOutput)) ||
        (status=activate(comp,midi,kEvent,kInput))) return status;
    Storage<T> input(ins), output(outs);
    const bool feeding=std::filesystem::exists(dir/"audio.f32");
    std::ifstream feed;
    if (feeding) {
        if (ins.main<0 || input.view[ins.main].numChannels!=2)return fail(89,"effect has no stereo input");
        auto src=dir/"audio.f32";
        if (p.frames>(std::numeric_limits<Frame>::max)()/8 ||
            std::filesystem::file_size(src)!=uint64(p.frames)*8)return fail(89,"incorrect input length");
        feed.open(src,std::ios::binary);
        if(!feed)return fail(89,"input unavailable");
    } else if(ins.main>=0) return fail(89,"missing effect input");
    Automation m;
    if((status=m.read(dir/"motion.tsv",p.frames)))return status;
    size_t next=0;
    ParameterChanges changes(m.peak);
    EventList list(p.peak);
    ProcessContext ctx{};
    ctx.sampleRate=setup.sampleRate;
    ctx.tempo=p.tempo;
    ctx.timeSigNumerator=4;
    ctx.timeSigDenominator=4;
    ctx.state=ProcessContext::kPlaying|ProcessContext::kTempoValid|ProcessContext::kTimeSigValid|
              ProcessContext::kProjectTimeMusicValid|ProcessContext::kContTimeValid|ProcessContext::kBarPositionValid;
    const double qpf=p.tempo/(60.0*setup.sampleRate);
    if (!std::isfinite(double(p.frames)*qpf)) return fail(86,"musical position overflow");
    ProcessData data{};
    data.processContext=&ctx;
    data.processMode=setup.processMode;
    data.symbolicSampleSize=setup.symbolicSampleSize;
    data.inputEvents=(midi.main>=0)?&list:nullptr;
    data.numInputs=int32(input.view.size());
    data.inputs=input.view.empty()?nullptr:input.view.data();
    data.numOutputs=int32(output.view.size());
    data.outputs=output.view.data();
    const Frame latency=ap->getLatencySamples();
    if (p.frames>(std::numeric_limits<Frame>::max)()-latency-1) return fail(86,"frame count overflow");
    const Frame end=p.frames+latency;
    // Process an off at the exact end even when the plug-in latency is zero.
    // It ends the voice but cannot extend the file.
    const Frame finish=end+(!p.edges.empty() && p.edges.back().time==end ? 1 : 0);
    Output sink(dir);
    if ((status=sink.open())) return status;
    Active active{comp,ap};
    if (comp->setActive(true)!=kResultOk) return fail(76,"setActive(true) failed");
    active.activated=true;
    if (!okOrOptional(ap->setProcessing(true))) return fail(77,"setProcessing(true) failed");
    active.processing=true;
    if(feeding)wire_resources::settle(dir,350);
#ifdef SYNTH_PREVIEW127_DIAG
    std::fprintf(stderr,"mode=%d bits=%d buses=%d/%d main=%d channels=%d event=%d latency=%lld max_events=%d\n",
                setup.processMode,int(sizeof(T)*8),data.numInputs,data.numOutputs,outs.main,
                output.view[outs.main].numChannels,midi.main,(long long)latency,p.peak);
#endif
    std::array<float,2*kQuantum> stereo{};
    size_t index=0;
    Frame sent=0;
    for (Frame base=0;base<finish;) {
        changes.clearQueue();
        while(next<m.v.size() && m.v[next].at==base) {
            const Change& ch=m.v[next++];
            int32 pos=0;
            auto* q=changes.addParameterData(ch.id,pos);
            if(!q||q->addPoint(0,ch.value,pos)!=kResultOk)return fail(91,"motion delivery failed",base);
        }
        data.inputParameterChanges=changes.getParameterCount()?&changes:nullptr;
        list.clear();
        while(index<p.edges.size() && p.edges[index].time==base) {
            if(!append(list,p.edges[index++],midi.main,qpf)) return fail(78,"event list overflow",base);
        }
        // Some instruments ignore a nonzero sampleOffset. Cutting only at
        // event edges works with those instruments and reduces block jitter.
        Frame block=finish-base;
        if (block>kQuantum) block=kQuantum;
        if (index<p.edges.size() && p.edges[index].time-base<block) block=p.edges[index].time-base;
        if (next<m.v.size() && m.v[next].at-base<block)block=m.v[next].at-base;
        if (block<=0) return fail(78,"out of order event",base);
        data.numSamples=int32(block);
        ctx.projectTimeSamples=base;
        ctx.continousTimeSamples=base;
        ctx.projectTimeMusic=double(base)*qpf;
        ctx.barPositionMusic=4.0*std::floor(ctx.projectTimeMusic*0.25);
        input.clear(true);
        if(feeding&&base<p.frames) {
            const auto n=(std::min)(block,p.frames-base);
            if(!feed.read(reinterpret_cast<char*>(stereo.data()),std::streamsize(8*n)))
                return fail(89,"partial effect input",base);
            auto& ch=input.data[ins.main].channels;
            for(Frame i=0;i<n;++i){
                if(!std::isfinite(stereo[2*i]) || !std::isfinite(stereo[2*i+1]))
                    return fail(89,"invalid source sample",base+i);
                ch[0][i]=T(stereo[2*i]);
                ch[1][i]=T(stereo[2*i+1]);
            }
            input.view[ins.main].silenceFlags=0;
        }
        output.clear(false);
        if(ap->process(data)!=kResultOk) return fail(79,"process() failed at frame",base);
        const auto& channels=output.data[outs.main].channels;
        const auto* l=channels[0];
        const auto* r=channels[channels.size()>1?1:0];
        size_t count=0;
        for(int32 i=0;i<int32(block);++i) {
            const T a=l[i], b=r[i];
            // Check before narrowing a double. Do not clip overs or normalize either take.
            constexpr T top=(std::numeric_limits<float>::max)();
            if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a)>top || std::abs(b)>top)
                return fail(80,"invalid stereo sample for float32",base+i);
            if (base+i<latency || base+i>=end) continue;
            stereo[count++]=static_cast<float>(a);
            stereo[count++]=static_cast<float>(b);
        }
        if (count) {
            if(!sink.stream.write(reinterpret_cast<const char*>(stereo.data()),std::streamsize(count*sizeof(float))))
                return fail(82,"output write failed",base);
            sent+=Frame(count/2);
        }
        base+=block;
    }
    if (sent!=p.frames || index!=p.edges.size() || next!=m.v.size()) return fail(79,"incomplete render");
    if ((status=active.stop())) return status;
    std::ofstream info(dir/"render.tsv");
    info<<sent<<'\t'<<latency<<'\t'<<next<<'\t'<<setup.processMode<<'\t'<<(8*sizeof(T))<<'\n';
    info.close();
    if (info.fail())return fail(82,"render report failed");
    return sink.commit();
}

inline int preview(IComponent* comp,const std::filesystem::path& dir) {
    static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559,
                  "preview.f32 requires IEEE binary32");
    // Supported deployment is Windows x64. Explicitly reject an incompatible ABI.
    const std::uint16_t little=1;
    if (*reinterpret_cast<const unsigned char*>(&little)!=1) return fail(86,"expected little-endian host");
    Phrase p;
    if (const int err=readPhrase(p,dir)) return err;
    if (!comp) return fail(72,"missing component");
    FUnknownPtr<IAudioProcessor> ap(comp);
    if (!ap) return fail(72,"missing IAudioProcessor");
    for (int32 mode : {int32(kOffline),int32(kRealtime)}) {
        for(int32 bits : {int32(kSample32),int32(kSample64)}) {
            if(!okOrOptional(ap->canProcessSampleSize(bits))) continue;
            ProcessSetup setup{mode,bits,kQuantum,double(p.rate)};
            if(ap->setupProcessing(setup)!=kResultOk) continue;
            if(bits==kSample32) return render<Sample32>(comp,ap,setup,p,dir);
            return render<Sample64>(comp,ap,setup,p,dir);
        }
    }
    return fail(74,"processor rejected sample rate or format");
}
} // namespace synth_preview127

inline int preview127(Steinberg::Vst::IComponent* comp,Steinberg::Vst::IEditController* ctl,const std::filesystem::path& dir) {
    // Processor state is already loaded. Reapplying the entire controller
    // inventory here would overwrite internal modulation or hidden parameters.
    (void)ctl;
    if(!dir.is_absolute())return synth_preview127::fail(85,"relative session path");
    try {return synth_preview127::preview(comp,dir);}
    catch(const std::bad_alloc&) {return synth_preview127::fail(84,"allocation failed");}
    catch(...) {return synth_preview127::fail(85,"preview exception");}
}
