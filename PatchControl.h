#pragma once
// Local mailbox owned by one editor. All host calls run on the message thread.
struct PatchControl {
 Patch& p;
 File box;
 String id;
 StringArray catalog;
 bool busy=false;
 int64 nextCheck=0, heartbeat=0;
 explicit PatchControl(Patch& host):p(host){}
 ~PatchControl(){disable();}
 static File base(){
  return File::getSpecialLocation(File::userApplicationDataDirectory).getSiblingFile("Local").getChildFile("Temp/JonzPatchHost/Control");
 }
 static var error(String msg){
  auto* obj=new DynamicObject();obj->setProperty("error",msg);return var(obj);
 }
 static var object(){return var(new DynamicObject());}
 static bool number(var x){return x.isInt()||x.isInt64()||x.isDouble();}
 void disable(){
  if(id.isEmpty())return;
  id.clear(); catalog.clear();
  box.getChildFile("active").deleteFile();
  box.deleteFile(); // Only removes an empty directory. Clients own pending files.
 }
 bool enable(){
  if(id.isNotEmpty())return true;
  id=Uuid().toString().substring(0,12);
  box=base().getChildFile(id);
  if(box.exists()||box.createDirectory().failed()||!box.getChildFile("active").replaceWithText("1")){
   id.clear();return false;
  }
  nextCheck=heartbeat=0;
  return true;
 }
 void scan(File folder,int depth=0){
  if(depth>8||folder.isSymbolicLink())return;
  for(auto f:folder.findChildFiles(File::findFilesAndDirectories,false)){
   if(f.isSymbolicLink())continue;
   if(f.hasFileExtension("vst3")){
    if(!f.getFileName().containsIgnoreCase("Jonz PatchHost"))catalog.addIfNotAlreadyThere(f.getFullPathName());
   }else if(f.isDirectory())scan(f,depth+1);
  }
 }
 var state(){
  auto o=object();
  o.getDynamicObject()->setProperty("instance",id);
  for(int i=0;i<2;++i)
   o.getDynamicObject()->setProperty(i?"instrument":"processor",p.node[i]?p.node[i]->getName():String());
  o.getDynamicObject()->setProperty("recording",p.capture.isRecording());
  o.getDynamicObject()->setProperty("previewing",p.capture.isPreviewing());
  o.getDynamicObject()->setProperty("notes",p.capture.getNoteCount());
  o.getDynamicObject()->setProperty("overflow",p.capture.hasOverflowed());
  o.getDynamicObject()->setProperty("bypass",p.direct.load());
  return o;
 }
 var handle(const var& q){
  if(id.isEmpty()||!q.isObject())return error("Control is off or invalid request.");
  auto op=q["op"].toString();
  if(op=="status")return state();
  if(op=="panic"){p.panic=true;return state();}
  if(op=="stop"){
   if(p.capture.isRecording())p.capture.stopRecording();
   if(p.capture.isPreviewing())p.capture.stopPreview();
   return state();
  }
  if(op=="record"){
   if(p.capture.isRecording()||p.capture.isPreviewing()||p.capture.hasTake())return error("Save and clear any previous take manually first.");
   p.capture.startRecording();return state();
  }
  if(op=="preview"){
   if(!p.node[1]||p.capture.isRecording()||p.capture.isPreviewing()||!p.capture.startPreview())return error("Need a stopped take and instrument.");
   return state();
  }
  auto query=q["search"].toString();
  auto start=q["start"];
  int offset=start.isInt()?int(start):0;
  if(offset<0||query.length()>128)return error("Invalid page or search.");
  Array<var> rows;
  auto page=[&](int next){
   auto o=object();o.getDynamicObject()->setProperty("items",rows);
   o.getDynamicObject()->setProperty("next",next);return o;
  };
  if(op=="plugins"){
   if(catalog.isEmpty()){
    scan(File("C:\\Program Files\\Common Files\\VST3"));
    scan(File::getSpecialLocation(File::userApplicationDataDirectory).getSiblingFile("Local").getChildFile("Programs/Common/VST3"));
    catalog.sortNatural();
   }
   for(int k=offset;k<catalog.size();++k){
    auto name=File(catalog[k]).getFileNameWithoutExtension();
    if(!name.containsIgnoreCase(query))continue;
    auto o=object();o.getDynamicObject()->setProperty("index",k);o.getDynamicObject()->setProperty("name",name);
    rows.add(o);if(rows.size()==32)return page(k+1);
   }
   return page(-1);
  }
  if(!q["slot"].isInt()||int(q["slot"])<1||int(q["slot"])>2)return error("Slot must be 1 or 2.");
  int i=int(q["slot"])-1;
  auto* n=p.node[i].get();
  const auto index=q["index"].isInt()?int(q["index"]):-1;
  if(op=="load"){
   if(n||p.path[i].isNotEmpty())return error("Occupied slot. Clear manually to replace.");
   if(p.capture.isRecording()||p.capture.isPreviewing())return error("Stop capture first.");
   if(index<0||index>=catalog.size()||File(catalog[index]).getFileNameWithoutExtension()!=q["name"].toString())
    return error("List plugins and use the exact name and index.");
   auto file=catalog[index];
   if(!p.load(i,file))return error(p.message);
   return state();
  }
  if(!n)return error("Empty slot.");
  bool programs=op=="presets"||op=="preset";
  auto& params=n->getParameters();
  int count=programs?n->getNumPrograms():params.size();
  if(op=="params"||op=="presets"){
   int end=offset>=count?count:offset+jmin(512,count-offset);
   for(int k=offset;k<end;++k){
    auto name=programs?n->getProgramName(k):params[k]->getName(128);
    if(!name.containsIgnoreCase(query))continue;
    auto o=object();auto* r=o.getDynamicObject();
    r->setProperty("index",k);r->setProperty("name",name);
    if(programs)r->setProperty("selected",k==n->getCurrentProgram());
    else{
     r->setProperty("value",params[k]->getValue());
     r->setProperty("display",params[k]->getText(params[k]->getValue(),128));
     r->setProperty("unit",params[k]->getLabel());
     r->setProperty("writable",params[k]->isAutomatable()&&!params[k]->isMetaParameter());
    }
    rows.add(o);if(rows.size()==32)return page(k+1<count?k+1:-1);
   }
   return page(end<count?end:-1);
  }
  if(index<0||index>=count||!q["name"].isString())return error("Check name and index.");
  if(op=="preset"){
   if(n->getProgramName(index)!=q["name"].toString()||p.capture.isRecording()||p.capture.isPreviewing())
    return error("Check program name and stop capture first.");
   p.panic=true;
   {ScopedLock lock(p.getCallbackLock());n->setCurrentProgram(index);}
   if(n->getCurrentProgram()!=index)return error("Program change not confirmed.");
  }else if(op=="set"){
   auto* a=params[index];auto v=q["value"];
   if(a->getName(128)!=q["name"].toString()||!a->isAutomatable()||a->isMetaParameter()||
      !number(v)||!std::isfinite(double(v))||double(v)<0||double(v)>1)return error("Check writable parameter name and value 0 to 1.");
   a->beginChangeGesture();a->setValueNotifyingHost(float(v));a->endChangeGesture();
   p.updateHostDisplay(AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));
   auto o=object();o.getDynamicObject()->setProperty("value",a->getValue());
   o.getDynamicObject()->setProperty("display",a->getText(a->getValue(),128));return o;
  }else return error("Unknown action.");
  p.updateHostDisplay(AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));
  return state();
 }
 void tick(){
  if(busy||id.isEmpty())return;
  const auto now=Time::currentTimeMillis();
  if(now<nextCheck)return;
  nextCheck=now+100;
  ScopedValueSetter<bool> guard(busy,true);
  if(now>=heartbeat){box.getChildFile("active").setLastModificationTime(Time(now));heartbeat=now+2000;}
  for(auto file:box.findChildFiles(File::findFiles,false,"*.req")){
   auto key=file.getFileNameWithoutExtension();
   if(key.length()!=32||!key.containsOnly("0123456789abcdef")||file.isSymbolicLink())continue;
   auto q=file.getSize()<=4096?JSON::parse(file):var();
   if(!file.deleteFile())continue;
   if(!q.isObject()||!number(q["until"])||double(q["until"])<now||double(q["until"])>now+31000)continue;
   auto response=handle(q);
   p.message="AI: "+q["op"].toString().substring(0,16)+(response.hasProperty("error")?" - "+response["error"].toString():"");
   box.getChildFile(key+".res").replaceWithText(JSON::toString(response,true));
   break;
  }
 }
};
