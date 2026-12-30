#include <juce_audio_utils/juce_audio_utils.h>
#include "core.h"
using namespace juce;
static const StringArray NOTES{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
static File presetDir(){ auto d=File::getSpecialLocation(File::userApplicationDataDirectory).getChildFile("Chainpull"); d.createDirectory(); return d; }

struct Proc : AudioProcessor {
  AudioParameterFloat *amount,*output; AudioParameterBool *tuning; AudioParameterChoice *key,*scale;
  SpinLock lock; Chain chain, live; Stats voice, song;
  Tuner tuner; IIRFilter f[2][9]; Reverb reverb; std::vector<float> echo[2], rec; int ep=0; float env=0; double sr=44100;
  std::atomic<int> recPos{-1}; std::atomic<float> inLv{0}, outLv{0};
  Proc():AudioProcessor(BusesProperties().withInput("In",AudioChannelSet::stereo()).withOutput("Out",AudioChannelSet::stereo())){
    addParameter(amount=new AudioParameterFloat({"amount",1},"Amount",0.f,1.f,.85f));
    addParameter(output=new AudioParameterFloat({"output",1},"Output",-12.f,12.f,0.f));
    addParameter(tuning=new AudioParameterBool({"tuning",1},"Tuning",false));
    addParameter(key=new AudioParameterChoice({"key",1},"Key",NOTES,0));
    addParameter(scale=new AudioParameterChoice({"scale",1},"Scale",{"Major","Minor"},1)); }
  void prepareToPlay(double s,int) override { sr=s; tuner=Tuner(); tuner.sr=s; reverb.setSampleRate(s); reverb.reset(); for(auto& e:echo)e.assign(size_t(s*2),0); for(auto& c:f)for(auto& q:c)q.reset(); recPos=-1; rec.assign(size_t(s*15),0); ep=0; env=0; }
  void releaseResources() override {}
  bool isBusesLayoutSupported(const BusesLayout& l) const override { auto o=l.getMainOutputChannelSet(); return o==l.getMainInputChannelSet()&&(o==AudioChannelSet::mono()||o==AudioChannelSet::stereo()); }
  void processBlock(AudioBuffer<float>& b,MidiBuffer&) override {
    ScopedNoDenormals nd; int n=b.getNumSamples(), ch=jmin(2,b.getNumChannels()); if(!ch||!n)return;
    { const SpinLock::ScopedTryLockType t(lock); if(t.isLocked())live=chain; }
    float a=*amount, gain=Decibels::decibelsToGain(output->get()); inLv=b.getMagnitude(0,n);
    int r=recPos; if(r>=0){ for(int i=0;i<n&&r<(int)rec.size();i++)rec[r++]=b.getSample(0,i); recPos=r; }
    if(*tuning) for(int i=0;i<n;i++){ float y=tuner.process(b.getSample(0,i),key->getIndex(),scale->getIndex()==1); for(int c=0;c<ch;c++)b.setSample(c,i,y); }
    for(int c=0;c<ch;c++){ f[c][0].setCoefficients(IIRCoefficients::makeHighPass(sr,20+60*a));
      for(int k=0;k<8;k++)f[c][k+1].setCoefficients(IIRCoefficients::makePeakFilter(sr,jmin((double)BANDS[k],sr*.45),1.2,Decibels::decibelsToGain(live.eq[k]*a))); }
    float ratio=1+(live.ratio-1)*a, att=float(std::exp(-1/(sr*.005))), rel=float(std::exp(-1/(sr*.12)));
    int len=(int)echo[0].size(), d=jlimit(1,len-1,int(live.delay*sr));
    for(int i=0;i<n;i++){ float x[2]{}, pk=0; for(int c=0;c<ch;c++){ x[c]=b.getSample(c,i); for(auto& q:f[c])x[c]=q.processSingleSampleRaw(x[c]); pk=jmax(pk,std::abs(x[c])); }
      env=pk+(env-pk)*(pk>env?att:rel); float over=jmax(0.f,Decibels::gainToDecibels(env)-live.threshold);
      float g=Decibels::decibelsToGain(over*(1/ratio-1)+3.f*a*(1-1/ratio));
      for(int c=0;c<ch;c++){ float y=x[c]*g, w=echo[c][(ep-d+len)%len]; echo[c][ep]=y+.3f*w; b.setSample(c,i,y+(live.delay>0?w*live.delayMix*a:0)); }
      ep=(ep+1)%len; }
    Reverb::Parameters p; p.roomSize=jlimit(0.f,.9f,live.decay/3); p.wetLevel=live.reverbMix*a; p.dryLevel=.5f; p.damping=.5f; reverb.setParameters(p);
    if(ch==2)reverb.processStereo(b.getWritePointer(0),b.getWritePointer(1),n); else reverb.processMono(b.getWritePointer(0),n);
    b.applyGain(gain); outLv=b.getMagnitude(0,n); }
  void setChain(const Chain& c){ const SpinLock::ScopedLockType t(lock); chain=c; }
  var toVar(){ auto* o=new DynamicObject(); Array<var> e; for(float v:chain.eq)e.add(v); o->setProperty("eq",e);
    o->setProperty("ratio",chain.ratio); o->setProperty("threshold",chain.threshold); o->setProperty("delay",chain.delay); o->setProperty("delayMix",chain.delayMix); o->setProperty("decay",chain.decay); o->setProperty("reverbMix",chain.reverbMix);
    for(auto* p:getParameters()){ auto* q=static_cast<AudioProcessorParameterWithID*>(p); o->setProperty(q->paramID,q->getValue()); } return var(o); }
  bool fromVar(const var& v){ auto* e=v["eq"].getArray(); if(!e||e->size()!=8)return false; Chain c; for(int i=0;i<8;i++)c.eq[i]=jlimit(-12.f,12.f,(float)(*e)[i]);
    auto g=[&](const char* k,float lo,float hi){ return jlimit(lo,hi,(float)v[k]); };
    c.ratio=g("ratio",1,6); c.threshold=g("threshold",-50,-10); c.delay=g("delay",0,1); c.delayMix=g("delayMix",0,.5f); c.decay=g("decay",.2f,3); c.reverbMix=g("reverbMix",0,.5f); setChain(c);
    for(auto* p:getParameters()){ auto* q=static_cast<AudioProcessorParameterWithID*>(p); if(v.hasProperty(Identifier(q->paramID)))q->setValueNotifyingHost((float)v[Identifier(q->paramID)]); } return true; }
  void getStateInformation(MemoryBlock& m) override { auto s=JSON::toString(toVar()); m.replaceAll(s.toRawUTF8(),s.getNumBytesAsUTF8()); }
  void setStateInformation(const void* d,int n) override { fromVar(JSON::parse(String::fromUTF8((const char*)d,n))); }
  AudioProcessorEditor* createEditor() override; bool hasEditor() const override { return true; }
  const String getName() const override { return "Chainpull"; } bool acceptsMidi() const override { return false; } bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 4; } int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {} const String getProgramName(int) override { return {}; } void changeProgramName(int,const String&) override {}
};

struct Editor : AudioProcessorEditor, FileDragAndDropTarget, ListBoxModel, Timer {
  Proc& p; int tab=0; String msg="Drop an acapella or song part here"; std::vector<float> wave; double wsr=44100;
  TextButton tabs[3]{TextButton("Song"),TextButton("Presets"),TextButton("Voice")}, open{"Open"}, beat{"Find key"}, save{"Save"}, star{"Star"}, exp{"Export"}, imp{"Import"}, record{"Record 15 s"};
  ToggleButton tune{"Tuning"}; ComboBox key,scale; Slider amount,output,range{Slider::TwoValueHorizontal,Slider::NoTextBox};
  TextEditor name,search; ListBox list{"presets",this}; Array<File> files; std::unique_ptr<FileChooser> chooser;
  std::unique_ptr<SliderParameterAttachment> a1,a2; std::unique_ptr<ButtonParameterAttachment> a3; std::unique_ptr<ComboBoxParameterAttachment> a4,a5;
  Editor(Proc& pr):AudioProcessorEditor(pr),p(pr){
    for(Component* c:std::initializer_list<Component*>{&tabs[0],&tabs[1],&tabs[2],&open,&beat,&save,&star,&exp,&imp,&record,&tune,&key,&scale,&amount,&output,&range,&name,&search,&list})addAndMakeVisible(c);
    for(int i=0;i<3;i++)tabs[i].onClick=[this,i]{ tab=i; layout(); };
    key.addItemList(NOTES,1); scale.addItemList({"Major","Minor"},1);
    a1=std::make_unique<SliderParameterAttachment>(*p.amount,amount); a2=std::make_unique<SliderParameterAttachment>(*p.output,output); a3=std::make_unique<ButtonParameterAttachment>(*p.tuning,tune);
    a4=std::make_unique<ComboBoxParameterAttachment>(*p.key,key); a5=std::make_unique<ComboBoxParameterAttachment>(*p.scale,scale);
    range.setRange(0,1); range.setMinAndMaxValues(0,1,dontSendNotification); range.onDragEnd=[this]{ study(); };
    open.onClick=[this]{ choose("*.wav;*.mp3;*.flac;*.aif;*.ogg",[this](File f){ loadSong(f); }); };
    beat.onClick=[this]{ choose("*.wav;*.mp3;*.flac;*.aif;*.ogg",[this](File f){ std::vector<float> x; double s; if(!read(f,x,s))return; int k=0; bool m=false; findKey(x,s,k,m); *p.key=k; *p.scale=m?1:0; *p.tuning=true; msg="Key guess: "+NOTES[k]+(m?" minor":" major"); repaint(); }); };
    record.onClick=[this]{ if(p.rec.empty())return; p.recPos=0; msg="Recording... press play in FL and sing for 15 s"; repaint(); };
    name.setTextToShowWhenEmpty("Preset name",Colours::grey); search.setTextToShowWhenEmpty("Search",Colours::grey); search.onTextChange=[this]{ refresh(); };
    save.onClick=[this]{ auto n=File::createLegalFileName(name.getText().trim()); if(n.isEmpty()){ msg="Type a name first"; }
      else { auto f=presetDir().getChildFile(n+".chainpull"); if(f.existsAsFile())f=f.getNonexistentSibling(); msg=f.replaceWithText(JSON::toString(p.toVar()))?"Saved "+f.getFileNameWithoutExtension():"Could not save"; refresh(); } repaint(); };
    star.onClick=[this]{ auto f=files[list.getSelectedRow()]; auto v=JSON::parse(f); if(auto* o=v.getDynamicObject()){ o->setProperty("star",!(bool)v["star"]); f.replaceWithText(JSON::toString(v)); refresh(); } };
    exp.onClick=[this]{ auto f=files[list.getSelectedRow()]; if(!f.existsAsFile())return; chooser=std::make_unique<FileChooser>("Export preset",File::getSpecialLocation(File::userDesktopDirectory).getChildFile(f.getFileName()),"*.chainpull");
      chooser->launchAsync(FileBrowserComponent::saveMode|FileBrowserComponent::warnAboutOverwriting,[f](const FileChooser& c){ if(c.getResult()!=File())f.copyFileTo(c.getResult()); }); };
    imp.onClick=[this]{ choose("*.chainpull",[this](File f){ import(f); }); };
    setSize(900,480); refresh(); layout(); startTimerHz(20); }
  void choose(String types,std::function<void(File)> fn){ chooser=std::make_unique<FileChooser>("Open",File(),types); chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,[fn](const FileChooser& c){ if(c.getResult().existsAsFile())fn(c.getResult()); }); }
  bool read(File f,std::vector<float>& x,double& s){ AudioFormatManager m; m.registerBasicFormats(); std::unique_ptr<AudioFormatReader> r(m.createReaderFor(f)); if(!r||r->lengthInSamples<1){ msg="Could not read that file"; repaint(); return false; }
    int n=(int)jmin(r->lengthInSamples,(int64)(r->sampleRate*600)); AudioBuffer<float> b(2,n); r->read(&b,0,n,0,true,true); x.resize(n); for(int i=0;i<n;i++)x[i]=.5f*(b.getSample(0,i)+b.getSample(1,i)); s=r->sampleRate; return true; }
  void loadSong(File f){ if(read(f,wave,wsr)){ range.setMinAndMaxValues(0,1,dontSendNotification); study(); } }
  void study(){ if(wave.empty())return; std::vector<float> part(wave.begin()+size_t(range.getMinValue()*wave.size()),wave.begin()+size_t(range.getMaxValue()*wave.size())); auto s=analyse(part,wsr);
    if(!s.ok)msg="Pick at least 3 seconds with sound"; else { p.song=s; p.setChain(fitChain(s,p.voice)); msg=p.voice.ok?"Fitted to your voice":"Song read. Now record your voice"; } repaint(); }
  void import(File f){ if(p.fromVar(JSON::parse(f))){ auto d=presetDir().getChildFile(f.getFileName()); if(d!=f){ if(d.existsAsFile())d=d.getNonexistentSibling(); f.copyFileTo(d); } msg="Preset loaded"; refresh(); } else msg="Not a Chainpull preset"; repaint(); }
  void refresh(){ files=presetDir().findChildFiles(File::findFiles,false,"*.chainpull"); files.removeIf([this](const File& f){ return !f.getFileName().containsIgnoreCase(search.getText()); });
    std::stable_sort(files.begin(),files.end(),[](const File& a,const File& b){ return (bool)JSON::parse(a)["star"]>(bool)JSON::parse(b)["star"]; }); list.deselectAllRows(); list.updateContent(); list.repaint(); }
  int getNumRows() override { return files.size(); }
  void paintListBoxItem(int r,Graphics& g,int w,int h,bool sel) override { if(r>=files.size())return; if(sel)g.fillAll(Colour(0xff223344)); g.setColour(Colours::white); g.drawText(((bool)JSON::parse(files[r])["star"]?"* ":"  ")+files[r].getFileNameWithoutExtension(),8,0,w,h,Justification::centredLeft); }
  void listBoxItemClicked(int r,const MouseEvent&) override { if(r<files.size()&&p.fromVar(JSON::parse(files[r]))){ msg="Loaded "+files[r].getFileNameWithoutExtension(); repaint(); } }
  bool isInterestedInFileDrag(const StringArray&) override { return true; }
  void filesDropped(const StringArray& s,int,int) override { File f(s[0]); if(f.hasFileExtension("chainpull"))import(f); else { tab=0; loadSong(f); layout(); } }
  void timerCallback() override { if(p.recPos>=0&&p.recPos>=(int)p.rec.size()){ auto s=analyse(p.rec,p.sr); p.recPos=-1; if(s.ok){ p.voice=s; if(p.song.ok)p.setChain(fitChain(p.song,s)); msg="Voice captured"; } else msg="No signal heard. Try again"; } repaint(); }
  void layout(){ for(Component* c:std::initializer_list<Component*>{&open,&range,&beat,&tune,&key,&scale})c->setVisible(tab==0);
    for(Component* c:std::initializer_list<Component*>{&name,&search,&list,&save,&star,&exp,&imp})c->setVisible(tab==1); record.setVisible(tab==2); resized(); repaint(); }
  void resized() override { for(int i=0;i<3;i++)tabs[i].setBounds(420+i*90,20,80,30);
    range.setBounds(40,270,820,24); open.setBounds(40,310,80,30); beat.setBounds(130,310,90,30); tune.setBounds(40,355,100,24); key.setBounds(150,355,70,24); scale.setBounds(230,355,90,24);
    search.setBounds(40,80,300,28); list.setBounds(40,115,500,200); name.setBounds(560,115,300,28); save.setBounds(560,150,70,28); star.setBounds(640,150,70,28); exp.setBounds(560,185,70,28); imp.setBounds(640,185,70,28);
    record.setBounds(40,140,140,36); amount.setBounds(380,355,240,30); output.setBounds(640,355,240,30); }
  void paint(Graphics& g) override { g.fillAll(Colours::black); g.setColour(Colours::white); g.setFont(20.f); g.drawText("C H A I N P U L L   SOUTHWEST",40,20,360,30,Justification::centredLeft);
    g.setFont(14.f); g.drawText("Amount",385,330,100,20,Justification::left); g.drawText("Output (dB)",645,330,100,20,Justification::left); g.drawText(msg,40,440,820,20,Justification::left);
    if(tab==0&&!wave.empty())for(int x=0;x<820;x++){ size_t a=size_t(x)*wave.size()/820,b=size_t(x+1)*wave.size()/820; float m=0; for(size_t i=a;i<b;i+=8)m=jmax(m,std::abs(wave[i])); g.setColour(x/820.0>=range.getMinValue()&&x/820.0<=range.getMaxValue()?Colour(0xff7ab0e8):Colours::darkgrey); g.drawVerticalLine(40+x,170-m*90,171+m*90); }
    g.setColour(Colour(0xff99bbff)); g.fillRect(380,400,int(240*jmin(1.f,p.inLv.load())),5); g.fillRect(640,400,int(240*jmin(1.f,p.outLv.load())),5); }
};
AudioProcessorEditor* Proc::createEditor(){ return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){ return new Proc(); }
