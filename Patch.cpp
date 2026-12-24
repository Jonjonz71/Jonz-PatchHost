#include <juce_audio_processors/juce_audio_processors.h>
#include "MidiCapture.h"
using namespace juce;

struct Panel : DocumentWindow {
 Panel(String title,AudioProcessor& p):DocumentWindow(title,Colours::black,closeButton){
  setUsingNativeTitleBar(true);
  auto* e=p.createEditorIfNeeded();
  if(!e)e=new GenericAudioProcessorEditor(p);
  setContentOwned(e,true); centreWithSize(getWidth(),getHeight());
 }
 void closeButtonPressed() override {setVisible(false);}
};

struct Patch: AudioProcessor {
 AudioPluginFormatManager fm;
 std::unique_ptr<AudioPluginInstance> node[2];
 std::unique_ptr<Panel> panel[2];
 String path[2],message="Choose a synth in slot 2 to begin.";
 MemoryBlock pending[2];
 AudioBuffer<float> temp;
 MidiBuffer synthMidi;
 MidiCaptureEngine capture;
 double rate=44100;int block=512;
 std::atomic<bool> direct{false},panic{false};
 std::atomic<int> hits[2]{};

 Patch():AudioProcessor(BusesProperties().withOutput("Main",AudioChannelSet::stereo(),true)){addDefaultFormatsToManager(fm);}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainOutputChannelSet()==AudioChannelSet::stereo();}
 const String getName()const override{return "Jonz PatchHost";}
 bool acceptsMidi()const override{return true;}
 bool producesMidi()const override{return false;}
 double getTailLengthSeconds()const override{return 2;}
 int getNumPrograms()override{return 1;}
 int getCurrentProgram()override{return 0;}
 void setCurrentProgram(int)override{}
 const String getProgramName(int)override{return {};}
 void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}
 AudioProcessorEditor* createEditor()override;

 void setup(AudioPluginInstance& n){
  n.setRateAndBufferSizeDetails(rate,block);n.setNonRealtime(isNonRealtime());n.prepareToPlay(rate,block);
 }
 void prepareToPlay(double sr,int bs)override{
  rate=sr;block=jmax(1,bs);temp.setSize(2,block);
  synthMidi.ensureSize(16384);
  for(auto& n:node)if(n)setup(*n);
 }
 void releaseResources()override{for(auto& n:node)if(n)n->releaseResources();}
 void reset()override{for(auto& n:node)if(n)n->reset();panic=true;}
 void run(AudioPluginInstance& n,AudioBuffer<float>& b,MidiBuffer& m){
  n.setPlayHead(getPlayHead());n.processBlock(b,m);n.setPlayHead(nullptr);
 }

 void processBlock(AudioBuffer<float>& b,MidiBuffer& m)override{
  ScopedNoDenormals quiet;b.clear();
  if(!m.isEmpty())++hits[0];
  bool stop=panic.exchange(false);
  if(stop){
   MidiBuffer flush;flush.ensureSize(1024);
   for(int ch=1;ch<=16;++ch)flush.addEvent(MidiMessage::allNotesOff(ch),0);
   flush.addEvents(m,0,-1,0);
   m.swapWith(flush);
  }
  if(node[0]&&!direct){
   if(b.getNumSamples()>temp.getNumSamples()){m.clear();panic=true;return;}
   AudioBuffer<float> scratch(temp.getArrayOfWritePointers(),2,b.getNumSamples());
   scratch.clear();run(*node[0],scratch,m);
  }

  // Capture processed MIDI between slot 1 and slot 2 (lock-free, allocation-free).
  // Runs BEFORE preview injection so preview never feeds back into the recorder.
  capture.processRecordingAudioBlock(m,b.getNumSamples(),rate,getPlayHead());

  synthMidi.clear();
  if(stop){
   capture.stopPreviewFromAudioThread(synthMidi);
   for(int ch=1;ch<=16;++ch){
    synthMidi.addEvent(MidiMessage::allNotesOff(ch),0);
    synthMidi.addEvent(MidiMessage::allSoundOff(ch),0);
   }
  }
  synthMidi.addEvents(m,0,-1,0);
  capture.processPreviewAudioBlock(synthMidi,b.getNumSamples(),rate);

  if(!synthMidi.isEmpty())++hits[1];
  if(node[1])run(*node[1],b,synthMidi);
  m.clear();
 }

 void show(int i){
  if(!node[i])return;
  if(!panel[i])panel[i]=std::make_unique<Panel>(node[i]->getName(),*node[i]);
  panel[i]->setVisible(true);panel[i]->toFront(true);
 }

 bool load(int i,String file,MemoryBlock data={},bool restore=false){
  std::unique_ptr<AudioPluginInstance> next;
  String err;
  if(file.isNotEmpty()){
   OwnedArray<PluginDescription> types;
   if(!file.containsIgnoreCase("Jonz PatchHost")&&file.endsWithIgnoreCase(".vst3"))
    for(auto* fmt:fm.getFormats())fmt->findAllTypesForFile(types,file);
   if(types.isEmpty())err="Cannot open this VST3. Check its location.";
   else if(types[0]->name.equalsIgnoreCase(getName()))err="PatchHost cannot host itself.";
   else next=fm.createPluginInstance(*types[0],rate,block,err);
   if(next){
    next->disableNonMainBuses();
    if(next->getTotalNumInputChannels()>2||next->getTotalNumOutputChannels()>2)err="Choose a mono or stereo plugin.";
    else if(i==0&&!next->producesMidi())err="This plugin reports no MIDI output. Choose a MIDI generator.";
    else if(i==1&&(!next->acceptsMidi()||next->getTotalNumOutputChannels()!=2))err="Choose a stereo instrument with MIDI input.";
    else {err.clear();setup(*next);if(data.getSize())next->setStateInformation(data.getData(),(int)data.getSize());}
   }else if(err.isEmpty())err="Plugin failed to load.";
   if(err.isNotEmpty()){message=err;if(!restore)return false;next.reset();}
  }
  panel[i].reset();
  {ScopedLock lock(getCallbackLock());node[i].swap(next);panic=true;}
  if(next)next->releaseResources();
  path[i]=file;pending[i]=node[i]?MemoryBlock():data;
  if(err.isEmpty())message=file.isEmpty()?"Slot cleared.":node[i]->getName()+" loaded.";
  setLatencySamples((node[0]?node[0]->getLatencySamples():0)+(node[1]?node[1]->getLatencySamples():0));
  if(!restore)updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
  return err.isEmpty();
 }

 void getStateInformation(MemoryBlock& dest)override{
  XmlElement root("JonzPatch");root.setAttribute("direct",direct.load());
  for(int i=0;i<2;++i){
   auto* s=root.createNewChildElement("Slot");s->setAttribute("path",path[i]);
   MemoryBlock bytes=pending[i];if(node[i])node[i]->getStateInformation(bytes);
   s->setAttribute("data",bytes.toBase64Encoding());
  }copyXmlToBinary(root,dest);
 }

 void setStateInformation(const void* d,int sz)override{
  auto xml=getXmlFromBinary(d,sz);if(!xml||!xml->hasTagName("JonzPatch")||xml->getNumChildElements()!=2)return;
  direct=xml->getBoolAttribute("direct");
  for(int i=0;i<2;++i){auto* s=xml->getChildElement(i);MemoryBlock bytes;bytes.fromBase64Encoding(s->getStringAttribute("data"));load(i,s->getStringAttribute("path"),bytes,true);}
 }
};

// Start a native file copy only once per gesture. The host may hide our
// editor during a drop, so never touch the source after entering OLE.
struct MidiDragButton final : TextButton {
 std::function<void()> beginDrag;
 bool armed=false;
 void mouseDown(const MouseEvent& e) override {
  armed=isEnabled() && e.mods.isLeftButtonDown();
 }
 void mouseDrag(const MouseEvent& e) override {
  if(!armed || !isEnabled() || e.getDistanceFromDragStart()<5) return;
  armed=false;
  auto start=beginDrag;
  if(start) start();
 }
 void mouseUp(const MouseEvent&) override {
  if(armed && isEnabled()) triggerClick();
  armed=false;
 }
};

static File makeDragFile(MidiCaptureEngine& capture, const File& folder, String& error){
 if(capture.isRecording() || !capture.hasTake()){
  error="Stop recording a take before dragging MIDI.";
  return {};
 }
 if(folder.createDirectory().failed()){
  error="Cannot create temporary folder. Use Save MIDI.";
  return {};
 }
 auto file=folder.getChildFile("PatchHost-"+Uuid().toString()+".mid");
 if(capture.saveMidiToFile(file,error)) return file;
 file.deleteFile();
 return {};
}

#include "PatchControl.h"
struct UI:AudioProcessorEditor,Timer{
 TextButton ai;
 PatchControl control;
 MidiDragButton dragBtn;
 Patch& p;
 TextButton choose[2],edit[2],clear[2],route,stop;
 TextButton recBtn,stopCapBtn,prevBtn,clearCapBtn,saveBtn;
 int last[2]{},light[2]{};
 std::unique_ptr<FileChooser> browser;
 File lastSaveDir;
 Colour mint{0xff68efc1},gold{0xffffbd68},ink{0xff12171e},recRed{0xffe05263},slate{0xff344151},darkBtn{0xff29333f};

 void button(TextButton& b,String text,int x,int y,int w,int h,Colour c,std::function<void()> fn){
  addAndMakeVisible(b);b.setBounds(x,y,w,h);b.setButtonText(text);b.onClick=fn;
  b.setColour(TextButton::buttonColourId,c);
  b.setColour(TextButton::textColourOffId,c==mint||c==gold?ink:Colours::white);
 }

 UI(Patch& proc):AudioProcessorEditor(proc),control(proc),p(proc){
  setSize(760,510);
  lastSaveDir=File::getSpecialLocation(File::userDocumentsDirectory);

  // Slot 1 (MIDI Processor)
  button(choose[0],"Choose VST3",402,120,117,34,mint,[this]{pick(0);});
  button(edit[0],"Open",529,120,86,34,slate,[this]{p.show(0);});
  button(clear[0],"Clear",625,120,79,34,darkBtn,[this]{p.load(0,{});});

  // MIDI Capture bar (between slot 1 and slot 2)
  button(recBtn,"Record",56,246,92,32,Colour(0xff6b2833),[this]{
   p.capture.startRecording();
   p.message="Recording processed MIDI...";
  });
  button(stopCapBtn,"Stop",156,246,76,32,slate,[this]{
   if(p.capture.isRecording()){
    p.capture.stopRecording();
    p.message="Captured "+String(p.capture.getNoteCount())+" notes ("+String(p.capture.getTakeDurationBeats(),1)+" beats)"+(p.capture.hasOverflowed()?" [OVERFLOW: incomplete]":"")+".";
   }else if(p.capture.isPreviewing()){
    p.capture.stopPreview();
    p.message="Preview stopped.";
   }
  });
  button(prevBtn,"Preview",240,246,98,32,slate,[this]{
   if(p.capture.startPreview())
    p.message="Previewing captured MIDI into slot 2...";
   else
    p.message="Nothing captured to preview.";
  });
  button(clearCapBtn,"Clear",346,246,78,32,darkBtn,[this]{
   p.capture.clearTake();
   p.message="Captured MIDI cleared.";
  });
  button(saveBtn,"Save MIDI",432,246,124,32,mint,[this]{saveMidiDialog();});
  button(dragBtn,"Drag MIDI",564,246,140,32,gold,[this]{
   p.message="Hold Drag MIDI and drop on a Sound slot or folder.";
  });
  dragBtn.setMouseCursor(MouseCursor::DraggingHandCursor);
  dragBtn.beginDrag=[this]{
   String err;
   const auto dir=File::getSpecialLocation(File::tempDirectory).getChildFile("JonzPatchHost-Drags");
   const auto file=makeDragFile(p.capture,dir,err);
   if(file==File()){p.message=err;return;}
   // Keep the file available for hosts that read asynchronously after drop.
   const auto cutoff=Time::getCurrentTime()-RelativeTime::days(7);
   for(const auto& old:dir.findChildFiles(File::findFiles,false,"PatchHost-*.mid"))
    if(old.getFileNameWithoutExtension().length()==42 && old.getLastModificationTime()<cutoff)
     old.deleteFile();
   p.message="MIDI ready. Drop on a Sound slot or folder.";
   Component::SafePointer<UI> safe(this);
   if(!DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()},false,&dragBtn)
      && safe!=nullptr) safe->p.message="Drag unavailable. Use Save MIDI.";
  };

  // Slot 2 (Instrument)
  button(choose[1],"Choose VST3",402,346,117,34,gold,[this]{pick(1);});
  button(edit[1],"Open",529,346,86,34,slate,[this]{p.show(1);});
  button(clear[1],"Clear",625,346,79,34,darkBtn,[this]{p.load(1,{});});

  // Top bar
  button(route,"Bypass MIDI",460,26,135,34,slate,[this]{p.direct=!p.direct;p.panic=true;p.updateHostDisplay(AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));});
  button(stop,"All notes off",605,26,117,34,Colour(0xff51343b),[this]{p.panic=true;});

  button(ai,"AI Off",355,26,96,34,slate,[this]{
   if(control.id.isNotEmpty()){control.disable();p.message="AI control off.";}
   else if(control.enable())p.message="Local AI control enabled. Keep this editor open.";
   else p.message="Could not start local AI control.";
   ai.setButtonText(control.id.isEmpty()?"AI Off":"AI On");
   ai.setColour(TextButton::buttonColourId,control.id.isEmpty()?slate:Colour(0xff177356));
  });
  startTimerHz(25);timerCallback();
 }

 ~UI()override{for(auto& w:p.panel)w.reset();}

 void saveMidiDialog(){
  if(p.capture.isRecording())p.capture.stopRecording();
  else p.capture.drainFifo();
  if(!p.capture.hasTake()){p.message="Nothing captured to save.";return;}
  String stamp=Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
  File suggested=lastSaveDir.getChildFile("JonzPatchHost-"+stamp+".mid");
  browser=std::make_unique<FileChooser>("Save Captured MIDI (960 PPQ)",suggested,"*.mid");
  browser->launchAsync(FileBrowserComponent::saveMode|FileBrowserComponent::canSelectFiles|FileBrowserComponent::warnAboutOverwriting,
   [safe=Component::SafePointer<UI>(this)](const FileChooser& fc){
    if(!safe)return;
    File f=fc.getResult();
    if(f==File())return;
    if(!f.hasFileExtension(".mid"))f=f.withFileExtension(".mid");
    safe->lastSaveDir=f.getParentDirectory();
    String err;
    if(safe->p.capture.saveMidiToFile(f,err))
     safe->p.message="Saved MIDI (960 PPQ): "+f.getFileName();
    else
     safe->p.message=err;
   });
 }

 void pick(int i){
  File root("C:\\Program Files\\Common Files\\VST3");
  StringArray paths;
  for(auto dir:{root,File::getSpecialLocation(File::userApplicationDataDirectory).getSiblingFile("Local").getChildFile("Programs/Common/VST3")}){
   for(auto f:dir.findChildFiles(File::findFilesAndDirectories,true,"*.vst3"))
    if(!f.getFullPathName().containsIgnoreCase("Jonz PatchHost")&&!f.getParentDirectory().getFullPathName().containsIgnoreCase(".vst3"))paths.addIfNotAlreadyThere(f.getFullPathName());
  }
  paths.sortNatural();
  PopupMenu menu;menu.addItem(1,"Browse for a VST3...");menu.addSeparator();
  for(int j=0;j<paths.size();++j)menu.addItem(j+2,File(paths[j]).getFileNameWithoutExtension());
  menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&choose[i]).withMaximumNumColumns(2),[safe=Component::SafePointer<UI>(this),paths,i,root](int id){
   if(!safe||id==0)return;
   if(id>1){safe->p.load(i,paths[id-2]);return;}
   safe->browser=std::make_unique<FileChooser>("Select VST3",root,"*.vst3");
   safe->browser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,[safe,i](const FileChooser& f){
    if(safe&&f.getResult().exists())safe->p.load(i,f.getResult().getFullPathName());
   });
  });
 }

 void timerCallback()override{
  p.capture.drainFifo();
  control.tick();
  for(int i=0;i<2;++i){
   int n=p.hits[i].load();light[i]=n!=last[i]?4:jmax(0,light[i]-1);last[i]=n;
   edit[i].setEnabled(p.node[i]!=nullptr);clear[i].setEnabled(p.path[i].isNotEmpty());
  }
  const bool rec=p.capture.isRecording();
  const bool prev=p.capture.isPreviewing();
  const bool has=p.capture.hasTake();

  recBtn.setColour(TextButton::buttonColourId,rec?recRed:Colour(0xff6b2833));
  recBtn.setButtonText(rec?"Recording...":"Record");
  stopCapBtn.setEnabled(rec||prev);
  prevBtn.setEnabled(has&&!rec);
  prevBtn.setColour(TextButton::buttonColourId,prev?mint:slate);
  prevBtn.setColour(TextButton::textColourOffId,prev?ink:Colours::white);
  clearCapBtn.setEnabled(has||rec||prev);
  saveBtn.setEnabled(has&&!rec);
  dragBtn.setEnabled(has&&!rec);

  route.setButtonText(p.direct?"Enable MIDI FX":"Bypass MIDI FX");
  repaint();
 }

 void paint(Graphics& g)override{
  g.fillAll(ink);
  auto txt=[&](String t,int x,int y,int w,float h,Colour c,Justification j=Justification::centredLeft){
   g.setColour(c);g.setFont(FontOptions(h,Font::bold));g.drawText(t,x,y,w,(int)h+6,j,true);
  };
  Colour grey(0xffa7b7c8);
  txt("JONZ",36,23,75,22,mint);txt("PatchHost",112,17,265,34,Colours::white);
  txt("v0.3.0",300,31,54,14,grey);

  // Slot 1 & Slot 2 cards
  int slotY[2]={82,308};
  for(int i=0;i<2;++i){
   int y=slotY[i];auto c=i?gold:mint;
   g.setColour(Colour(0xff202934));g.fillRoundedRectangle(36.f,float(y),688.f,104.f,12.f);
   g.setColour(light[i]?c:Colour(0xff52606d));g.fillEllipse(60.f,float(y+23),10.f,10.f);
   txt(i?"02    INSTRUMENT  /  MIDI IN":"01    MIDI PROCESSOR  /  MIDI IN",81,y+15,310,15,c);
   txt(p.node[i]?p.node[i]->getName():(p.path[i].isNotEmpty()?"Missing plugin":(i?"Choose an instrument":"Direct MIDI")),59,y+42,333,25,Colours::white);
  }

  // MIDI Capture card (between Slot 1 and Slot 2)
  const int cy=200;
  g.setColour(Colour(0xff1a222c));g.fillRoundedRectangle(36.f,float(cy),688.f,94.f,12.f);
  g.setColour(Colour(0xff2c3847));g.drawRoundedRectangle(36.5f,float(cy)+0.5f,687.f,93.f,12.f,1.f);

  const bool rec=p.capture.isRecording();
  const bool prev=p.capture.isPreviewing();
  const bool has=p.capture.hasTake();
  const bool ovf=p.capture.hasOverflowed();

  Colour dotCol=rec?recRed:(prev?mint:(has?gold:Colour(0xff52606d)));
  g.setColour(dotCol);g.fillEllipse(60.f,float(cy+20),10.f,10.f);
  txt("MIDI CAPTURE  /  POST-PROCESSOR",81,cy+12,310,14,rec?recRed:mint);

  String stateStr=rec?"RECORDING":(prev?"PREVIEWING":(has?"READY":"IDLE"));
  String status=stateStr+"  |  "+String(p.capture.getNoteCount())+" notes  |  "
   +String(p.capture.getTakeDurationBeats(),1)+" beats  |  "
   +String(p.capture.getCurrentBpm(),1)+" BPM";
  if(ovf)status+="  |  OVERFLOW";
  txt(status,392,cy+12,312,13,ovf?recRed:grey,Justification::centredRight);

  txt(p.direct?"MIDI FX bypassed":(p.node[0]?"Processed MIDI -> Capture -> Instrument":"Direct MIDI -> Capture -> Instrument"),52,424,420,14,mint);
  txt(control.id.isEmpty()?String("STEREO OUT   /   MASCHINE"):"AI  /  "+control.id,480,424,240,14,gold,Justification::centredRight);
  txt(p.message,36,466,688,16,grey);
 }
};

AudioProcessorEditor* Patch::createEditor(){return new UI(*this);}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new Patch();}
