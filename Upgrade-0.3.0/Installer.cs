using System;
using System.IO;
using System.Security.Cryptography;
using System.Reflection;
using System.Windows.Forms;
using System.Collections.Generic;
class Installer {
 const string Name="Jonz PatchHost.vst3";
 static string[] files={@"Contents\x86_64-win\Jonz PatchHost.vst3",@"Contents\Resources\moduleinfo.json"};
 
 static string Hash(Stream input){using(input)using(var sha=SHA256.Create())return BitConverter.ToString(sha.ComputeHash(input)).Replace("-","");}
 static Stream Payload(int i){return Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"+i);}
 static void CheckPath(string path){
  for(var d=new DirectoryInfo(path);d!=null;d=d.Parent)
   if(d.Exists&&(d.Attributes&FileAttributes.ReparsePoint)!=0)throw new IOException("Unexpected link at "+d.FullName);
 }
 static bool Matches(string dir,string[] check){
  for(int i=0;i<2;i++){
   string f=Path.Combine(dir,files[i]);CheckPath(Path.GetDirectoryName(f));
   if(!File.Exists(f)||(File.GetAttributes(f)&FileAttributes.ReparsePoint)!=0||Hash(File.OpenRead(f))!=check[i])return false;
  }
  return true;
 }
 static string Install(string common){
  string root=Path.Combine(common,"VST3"),target=Path.Combine(root,Name),nested=Path.Combine(root,"VST3",Name);
  string backup=Path.Combine(common,"Jonz PatchHost Backups",DateTime.Now.ToString("yyyyMMdd-HHmmss")+"-"+Guid.NewGuid().ToString("N").Substring(0,8));
  CheckPath(root);CheckPath(backup);CheckPath(nested);CheckPath(target);
  string[] current={Hash(Payload(0)),Hash(Payload(1))};
  var plan=new Dictionary<string,string>();
  foreach(var path in new[]{target,nested}){
   if(!Directory.Exists(path))continue;
   bool same=Matches(path,current);
   if(!same && !Matches(path,new string[]{"CB60C3955F9937D2ECD78FDE9DBAC3D15C5596FAD88B1B25CA71EA7933ACBE84","5BF3CED7291866C08AAE3AA441FDF710DC3B4326F3B32016EB753296912B2A4C"}) && !Matches(path,new string[]{"430CE7A9629A5FA5EC63EB923D52906F0B3BD38A810DD74DDD7C2D94EBAFFC76","2747FD858D9767CDB8D91447F200DC69A9C80B7518E1FC5B419ADD689DA0207E"}) && !Matches(path,new string[]{"35673D0B92196EE5D74FABD1C60D4094828F2B48EC99FD614627D823DFFCB9AF","D9D44082959682089B8A130ACD3162C07E8C71F0AF3C25D1B0DFB2284921C84E"}))throw new IOException("Unrecognized version. No changes made to "+path);
   if(path==target&&same)continue;
   plan.Add(path,Path.Combine(backup,path==target?"Previous.bundle":"Nested.bundle"));
  }
  bool needsCopy=!Directory.Exists(target)||plan.ContainsKey(target);
  if(!needsCopy&&plan.Count==0)return "Jonz PatchHost 0.3.0 is already installed.";
  Directory.CreateDirectory(root);Directory.CreateDirectory(backup);
  string stage=Path.Combine(backup,"staging.bundle");
  if(needsCopy){
   for(int i=0;i<2;i++){
    string f=Path.Combine(stage,files[i]);Directory.CreateDirectory(Path.GetDirectoryName(f));
    using(var input=Payload(i))using(var output=new FileStream(f,FileMode.CreateNew))input.CopyTo(output);
   }
   if(!Matches(stage,current))throw new IOException("Package verification failed.");
  }
  var moved=new Dictionary<string,string>();
  bool replaced=false;
  try{
   foreach(var pair in plan){Directory.Move(pair.Key,pair.Value);moved.Add(pair.Key,pair.Value);}
   if(needsCopy){Directory.Move(stage,target);replaced=true;}
   if(!Matches(target,current))throw new IOException("Verification failed.");
  }catch{
   if(replaced)Directory.Move(target,stage);
   foreach(var pair in moved)Directory.Move(pair.Value,pair.Key);
   throw;
  }
  return "Installed Jonz PatchHost 0.3.0 in "+target+(moved.Count>0?"\n\nBackup saved in "+backup:"")+"\n\nRestart Maschine and rescan plug-ins.";
 }
 [STAThread] static int Main(){
#if TEST
  Console.WriteLine(Install(Path.Combine(Environment.CurrentDirectory,"MockCommon")));return 0;
#else
  const string title="Jonz PatchHost 0.3.0";
  if(MessageBox.Show("Close Maschine and other audio hosts before continuing. Install PatchHost with optional local AI controls for all users? The previous supported version will be backed up.",title,MessageBoxButtons.OKCancel)!=DialogResult.OK)return 1;
  try{MessageBox.Show(Install(@"C:\Program Files\Common Files"),title);return 0;}
  catch(Exception ex){MessageBox.Show(ex.Message+"\nClose any open audio hosts and try again.",title);return 1;}
#endif
 }
}


