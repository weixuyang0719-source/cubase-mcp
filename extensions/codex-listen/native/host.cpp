#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstchannelcontextinfo.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include <windows.h>
#include <vector>
#include <iostream>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <thread>
#include <cstring>
using namespace Steinberg;using namespace Steinberg::Vst;
using Clock=std::chrono::steady_clock;
template<typename T>int test(const char* path,const char* audio,int rate,int channels,bool alt){
 std::ifstream f(audio,std::ios::binary|std::ios::ate);if(!f)return 8;
 auto size=size_t(f.tellg());std::vector<float> wave(size/4);f.seekg(0);f.read((char*)wave.data(),size);
 std::string err;auto module=VST3::Hosting::Module::create(path,err);
 if(!module){std::cerr<<err;return 2;}
 auto& factory=module->getFactory();auto comp=factory.createInstance<IComponent>(factory.classInfos()[0].ID());
 auto host=owned(new HostApplication);
 if(!comp||comp->initialize(host)!=kResultOk)return 3;
 FUnknownPtr<IAudioProcessor> proc(comp);FUnknownPtr<ChannelContext::IInfoListener> info(comp);
 if(!proc||!info)return 4;
 auto labels=HostAttributeList::make();labels->setString(ChannelContext::kChannelNameKey,alt?STR16("Pad"):STR16("Stereo Out"));
 info->setChannelContextInfos(labels);
 SpeakerArrangement arr=channels==2?SpeakerArr::kStereo:SpeakerArr::kMono;
 if(proc->setBusArrangements(&arr,1,&arr,1)!=kResultOk)return 5;
 ProcessSetup setup{kRealtime,sizeof(T)==4?kSample32:kSample64,4096,double(rate)};
 if(proc->setupProcessing(setup)!=kResultOk||comp->setActive(true)!=kResultOk)return 6;
 proc->setProcessing(true);
 ProcessData data;AudioBusBuffers a,b;T in[2][4096]{},out[2][4096]{};
 T* ip[]={in[0],in[1]};T* op[]={out[0],out[1]};
 a.numChannels=b.numChannels=channels;data.symbolicSampleSize=setup.symbolicSampleSize;
 a.channelBuffers32=(float**)ip;b.channelBuffers32=(float**)op;
 ProcessContext c{};data.numInputs=data.numOutputs=1;data.inputs=&a;data.outputs=&b;
 std::cout<<"ready "<<proc->getLatencySamples()<<std::endl;
 std::string mode;long long start,frames,loop,cont;int bs;double bpm;
 while(std::cin>>mode>>start>>frames>>loop>>cont>>bs>>bpm){
  if(mode=="end")break;
  if(bs<1||bs>4096||bpm<=0)return 7;
  bool baseline=mode=="base"||mode=="pacedbase",omit=mode=="missing",pace=mode=="paced"||mode=="pacedbase",inplace=mode=="inplace";
  b.channelBuffers32=(float**)(inplace?ip:op);data.processContext=omit?nullptr:&c;
  data.processMode=mode=="offline"?kOffline:kRealtime;
  c.state=ProcessContext::kTempoValid|ProcessContext::kTimeSigValid|ProcessContext::kContTimeValid|
    ProcessContext::kProjectTimeMusicValid|ProcessContext::kBarPositionValid;
  if(mode!="stop")c.state|=ProcessContext::kPlaying;
  if(loop)c.state|=ProcessContext::kCycleValid|ProcessContext::kCycleActive;
  c.sampleRate=rate;c.tempo=bpm;c.timeSigNumerator=4;c.timeSigDenominator=4;
  c.cycleStartMusic=0;c.cycleEndMusic=loop*bpm/(60.0*rate);
  std::vector<double> timings;timings.reserve(size_t(frames/bs)+1000);
  long long n=0,bad=0,late=0;
  auto startWall=Clock::now();
  while(n<frames){
    long long pos=loop?(start+n)%loop:start+n;
    int count=int(std::min<long long>(bs,frames-n));if(loop)count=int(std::min<long long>(count,loop-pos));
    c.projectTimeSamples=pos;c.continousTimeSamples=cont+n;c.projectTimeMusic=pos*bpm/(60.0*rate);
    c.barPositionMusic=floor(c.projectTimeMusic/4)*4;
    for(int i=0;i<count;++i)for(int j=0;j<channels;++j)
      in[j][i]=mode=="silent"?0:T(wave[((pos+i)*2+j)%wave.size()]);
    data.numSamples=count;
    auto before=Clock::now();
    if(baseline){for(int k=0;k<channels;k++)memcpy(op[k],ip[k],count*sizeof(T));}
    else if(proc->process(data)!=kResultOk)return 9;
    auto after=Clock::now();
    double us=std::chrono::duration<double,std::micro>(after-before).count();
    timings.push_back(us);if(us>count*1.e6/rate)++late;
    for(int j=0;j<channels;++j)if(memcmp(inplace?ip[j]:op[j],ip[j],count*sizeof(T)))++bad;
    n+=count;
    if(pace)std::this_thread::sleep_until(startWall+std::chrono::duration<double>(double(n)/rate));
  }
  std::sort(timings.begin(),timings.end());double sum=0;for(double t:timings)sum+=t;
  std::cout<<timings.size()<<" "<<bad<<" "<<late<<" "<<sum/timings.size()<<" "<<timings[timings.size()*99/100]<<" "<<timings.back()<<" "<<std::chrono::duration<double>(Clock::now()-startWall).count()<<std::endl;
 }
 proc->setProcessing(false);comp->setActive(false);comp->terminate();return 0;
}
int main(int argc,char**argv){
 if(argc<7)return 1;
 return atoi(argv[5])==64?test<double>(argv[1],argv[2],atoi(argv[3]),atoi(argv[4]),atoi(argv[6])):
 test<float>(argv[1],argv[2],atoi(argv[3]),atoi(argv[4]),atoi(argv[6]));
}
