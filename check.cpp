#define JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED 1
#include "Patch.cpp"
#include <cstdio>

int main(int argc,char** argv){
 ScopedJuceInitialiser_GUI init;
 String root="C:\\Program Files\\Common Files\\VST3\\";
 Patch p;p.prepareToPlay(48000,512);
 if(argc>1 && String(argv[1])=="--control-test"){
  UI ui(p);
  if(ui.control.id.isNotEmpty()||!ui.control.enable())return 21;
  printf("%s\n",ui.control.id.toRawUTF8());fflush(stdout);
  auto end=Time::getMillisecondCounterHiRes()+90000;
  while(Time::getMillisecondCounterHiRes()<end){
   ui.timerCallback();
   auto endFile=File::getCurrentWorkingDirectory().getChildFile(ui.control.id+".done");if(endFile.existsAsFile()){endFile.deleteFile();break;}
   Thread::sleep(20);
  }
  ui.control.disable();p.releaseResources();return 0;
 }
 if(!p.load(1,root+"Surge Synth Team\\Surge XT.vst3")){puts(p.message.toRawUTF8());return 1;}
 puts("Surge loaded");fflush(stdout);
 if(!p.load(0,root+(argc>1?String(argv[1]):"Chordjam_64.vst3"))){puts(p.message.toRawUTF8());return 2;}
 puts("MIDI processor loaded");fflush(stdout);
 auto test=[](Patch& h){
  AudioBuffer<float>b(2,512);MidiBuffer m;h.processBlock(b,m);
  float peak=0;int before=h.hits[1];
  for(int i=0;i<30;i++){
   if(i==0)m.addEvent(MidiMessage::noteOn(1,60,(uint8)85),0);
   if(i==10)m.addEvent(MidiMessage::noteOff(1,60),0);
   h.processBlock(b,m);peak=jmax(peak,b.getMagnitude(0,512));
  }
  printf("MIDI output blocks: %d, peak %f\n",h.hits[1]-before,peak);fflush(stdout);return peak>0&&h.hits[1]>before;
 };
 bool routed=test(p);
 {
  std::unique_ptr<AudioProcessorEditor> ed(p.createEditor());
  ed->setVisible(true);
  Image im(Image::RGB,ed->getWidth(),ed->getHeight(),true,SoftwareImageType());
  Graphics g(im);ed->paintEntireComponent(g,true);
  File outDir=File::getCurrentWorkingDirectory().getChildFile("build-030");
  outDir.createDirectory();
  FileOutputStream out(outDir.getChildFile("panel-030.png"));
  out.setPosition(0);out.truncate();PNGImageFormat().writeImageToStream(im,out);
 }
 MemoryBlock saved;p.getStateInformation(saved);p.releaseResources();
 Patch q;q.prepareToPlay(48000,512);q.setStateInformation(saved.getData(),(int)saved.getSize());
 if(!q.node[0]||!q.node[1])return 3;
 puts("Both slots restored");q.direct=true;q.panic=true;if(!test(q))return 4;
 q.releaseResources();

 File vst=argc>2?File(argv[2]):File::getCurrentWorkingDirectory().getChildFile("build-030/Patch_artefacts/Release/VST3/Jonz PatchHost.vst3");
 OwnedArray<PluginDescription> types;for(auto* fmt:p.fm.getFormats())fmt->findAllTypesForFile(types,vst.getFullPathName());
 if(types.isEmpty()){printf("VST3 not found at %s\n",vst.getFullPathName().toRawUTF8());return 6;}
 String err;auto real=p.fm.createPluginInstance(*types[0],48000,512,err);if(!real)return 7;
 real->prepareToPlay(48000,512); XmlElement outer("VST3PluginState");outer.createNewChildElement("IComponent")->addTextElement(saved.toBase64Encoding());
 MemoryBlock packed;AudioProcessor::copyXmlToBinary(outer,packed);
 real->setStateInformation(packed.getData(),(int)packed.getSize());
 MemoryBlock session;real->getStateInformation(session);
 real->releaseResources();real.reset();
 real=p.fm.createPluginInstance(*types[0],48000,512,err);if(!real)return 9;
 real->prepareToPlay(48000,512);real->setStateInformation(session.getData(),(int)session.getSize());

 AudioBuffer<float> audio(2,512);MidiBuffer midi;float peak=0;
 for(int i=0;i<45;++i){audio.clear();if(i==2)midi.addEvent(MidiMessage::noteOn(1,60,(uint8)85),0);if(i==20)midi.addEvent(MidiMessage::noteOff(1,60),0);real->processBlock(audio,midi);peak=jmax(peak,audio.getMagnitude(0,512));}
 printf("Packaged VST3 restored chain peak: %f\n",peak);real->releaseResources();
 if(peak==0)return 8;
 return routed?0:5;
}
