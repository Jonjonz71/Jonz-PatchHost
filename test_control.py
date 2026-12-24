import subprocess as sp,sys,json,pathlib,time
from pathlib import Path
host=sp.Popen([r'build-030\Release\Check.exe','--control-test'],stdout=sp.PIPE,text=True)
sid=host.stdout.readline().strip()
assert len(sid)==12,sid
bridge=sp.Popen([sys.executable,sys.argv[1]],stdin=sp.PIPE,stdout=sp.PIPE,text=True)
def ask(method,**params):
 bridge.stdin.write(json.dumps(dict(id=1,jsonrpc='2.0',method=method,params=params))+'\n')
 bridge.stdin.flush()
 return json.loads(bridge.stdout.readline())['result']
def call(op,bad=False,**kw):
 if op!='instances':kw['instance']=sid
 r=ask('tools/call',name='patch_'+op,arguments=kw)
 msg=r['content'][0]['text']
 assert r['isError']==bad,(op,msg)
 return msg if bad else json.loads(msg)
try:
 tools=ask('tools/list')['tools']
 print(len(tools),'tools',flush=True)
 assert sid in call('instances')
 print(call('status'))
 for slot,name in [(1,'Chordjam_64'),(2,'Surge XT')]:
  options=call('plugins',search=name,start=0)['items']
  print(options,flush=True)
  pick=next(x for x in options if x['name']==name)
  print(call('load',slot=slot,**pick),flush=True)
  print(call('load',slot=slot,bad=True,**pick))
  print('Programs',str(call('presets',slot=slot,search='',start=0))[:200])
 def get():return call('params',slot=2,search='cutoff',start=0)['items']
 items=get()
 print('Parameters',items[:3],flush=True)
 a=next(x for x in items if x['writable'] and x['name'])
 args=dict(slot=2,index=a['index'],name=a['name'])
 print(call('set',bad=True,**dict(args,name='wrong'),value=.25))
 print(call('set',**args,value=.25 if a['value']!=.25 else .75))
 assert next(x for x in get() if x['index']==a['index'])['value']!=a['value']
 print('Restored',call('set',**args,value=a['value']))
 assert call('record')['recording']
 call('record',bad=True)
 assert not call('stop')['recording']
 call('panic')
 print('Control tests passed')
finally:
 Path(sid+'.done').touch()
 host.wait(timeout=15)
 assert sid not in call('instances')
 bridge.stdin.close()
 bridge.wait(timeout=5)
