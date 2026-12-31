// Real processor, asynchronous FCPE and message dispatch. No audio device.
// 0 left, 1 right, 2 dual, 3 silent, 4-6 short, 7 anti-phase, 8 bleed, 9 mono.
static int runCaptureChannelRegression()
{
    using namespace OpenTune;
    juce::ScopedJuceInitialiser_GUI gui;
    ContractProcessDrain drain;
    OpenTuneAudioProcessor proc; proc.setRateAndBufferSizeDetails(48000.,256);proc.prepareToPlay(48000.,256);
    auto* session=proc.getCaptureSession();
    int index=0;
    for(int ch:{0,1,2,3,7,8,4,5,6,9}){
        int blocks=ch>=4&&ch<7?1:188;int n=ch==4?1:ch==5?64:256;
        const int channels = ch==9 ? 1 : 2;
        if (channels==1) session->prepareToPlay(48000.,256,channels);
        if(!session->armNewCapture())return 5;
        juce::AudioBuffer<float> pcm(channels,n);
        auto off=48000*(1+2*index++);
        for(int j=0;j<blocks;++j){
            pcm.clear();
            for(int k=0;k<n;++k){
                double x=6.28318530718*220.*(j*n+k)/48000.;
                float y=ch==4 ? .125f : float(.16*sin(x)+.08*sin(2*x));
                if(ch==8)pcm.setSample(0,k,y*.0001f);
                else if(ch!=1 && ch!=3)pcm.setSample(0,k,y);
                if(ch==7)pcm.setSample(1,k,-y);
                if(ch==1||ch==2||ch==8)pcm.setSample(1,k,y);
            }
            session->processBlock(pcm,off+j*n,48000.,true);
        }
        session->stopCapture();session->tick();
        auto start=juce::Time::getMillisecondCounterHiRes();
        bool complete=false;
        for(int k=0;k<500&&!complete;k++){
            MSG msg{};while(PeekMessageW(&msg,0,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
            session->tick();
            for(auto& x:session->listSegments()){
                auto seg=session->findSegmentByContentKey(x.contentKey);if(!seg||seg->hostStartSample.load()!=off)continue;
                auto snap=proc.getContentSnapshot(x.contentKey);
                if(!snap||!snap->pitchCurve||!snap->audioBuffer)continue;
                auto f0=snap->pitchCurve->getOriginalF0();
                if(f0.empty())continue;
                auto audio=snap->audioBuffer;int len=audio->getNumSamples();
                std::cout<<"capture case="<<ch<<" len="<<len<<" channels="<<audio->getNumChannels()<<" L="<<audio->getMagnitude(0,0,len)<<" R="<<(audio->getNumChannels()>1?audio->getMagnitude(1,0,len):-1.f)
                <<" frames="<<f0.size()<<" voiced="<<std::count_if(f0.begin(),f0.end(),[](float f){return f>0;})<<" midHz="<<f0[f0.size()/2]<<" ms="<<juce::Time::getMillisecondCounterHiRes()-start<<std::endl;
                if(len!=n*blocks || audio->getNumChannels()!=channels)return 6;
                if(ch>=4 && ch<=6) {
                    if(audio->getMagnitude(0,0,len)<.1f)return 13;
                }
                if(blocks>1) {
                    const auto energy=snap->pitchCurve->getOriginalEnergy();
                    auto voiced=std::count_if(f0.begin(),f0.end(),[](float f){return f>0;});
                    if(f0.size()!=101 || energy.size()!=f0.size() || voiced!=(ch==3?0:101))return 7;
                    if(ch!=3 && (std::abs(f0[50]-220.f)>2.f || !(energy[50]>.05f)))return 8;
                    if(ch==3 && energy[50]!=0)return 9;
                    if(ch==1 && (audio->getMagnitude(0,0,len)!=0 || audio->getMagnitude(1,0,len)<.2f))return 10;
                    if(ch==7 && audio->getSample(0,10)!=-audio->getSample(1,10))return 11;
                    std::cout<<"energy="<<energy[50]<<std::endl;
                }
                complete=true;
            }
            juce::Thread::sleep(10);
        }
        if(!complete)return 12;
    }
    proc.releaseResources();return 0;
}
