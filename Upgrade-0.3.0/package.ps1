$compiler="C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$bundle="..\build-030\Patch_artefacts\Release\VST3\Jonz PatchHost.vst3\Contents"
$argsCommon=@('/nologo','/platform:x64',"/resource:$bundle\x86_64-win\Jonz PatchHost.vst3,payload0","/resource:$bundle\Resources\moduleinfo.json,payload1",'/r:System.Windows.Forms.dll','Installer.cs')
& $compiler /define:TEST /out:TestSetup.exe @argsCommon
if($LASTEXITCODE){throw 'Setup test build failed'}
.\TestSetup.exe
if($LASTEXITCODE){throw 'Setup test failed'}
& $compiler /target:winexe /win32manifest:setup.manifest /out:Jonz-PatchHost-0.3.0-Setup.exe @argsCommon
if($LASTEXITCODE){throw 'Setup build failed'}

