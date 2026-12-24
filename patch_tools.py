# PatchHost v0.3: local, opt-in editor sessions. No network listener.
import re
def patch_root():
    return Path(os.environ['APPDATA']).parent/'Local'/'Temp'/'JonzPatchHost'/'Control'
def patch_instances():
    def live(d):
        try:
            return bool(re.fullmatch('[0-9a-f]{12}',d.name)) and not d.is_symlink() and not d.is_junction() and abs(time.time()-(d/'active').stat().st_mtime)<8
        except OSError:return False
    return sorted(d.name for d in patch_root().glob('*') if live(d))
def patch_send(instance,op,**args):
    if instance not in patch_instances():raise ValueError('Open PatchHost and turn on AI for this instance.')
    if op not in ('status','plugins','params','presets','record','stop','preview','panic','load','set','preset'):raise ValueError('Unknown action')
    if 'slot' in args:check(args['slot'],1,2)
    for key in ('index','start'):
        if key in args:check(args[key],0,2147483647)
    for key in ('search','name'):
        if key in args and (not isinstance(args[key],str) or len(args[key])>512):raise ValueError('Invalid text')
    if 'value' in args and (type(args['value']) not in (int,float) or not 0<=args['value']<=1):raise ValueError('Value must be 0 to 1')
    d=patch_root()/instance
    token=uuid.uuid4().hex
    tmp,req,res=[d/(token+ext) for ext in ('.tmp','.req','.res')]
    data=json.dumps(dict(op=op,until=int(time.time()*1000)+5000,**args),allow_nan=False).encode()
    if len(data)>4096:raise ValueError('Request too large')
    try:
        with tmp.open('xb') as f:f.write(data)
        tmp.rename(req)
        deadline=time.monotonic()+30
        while time.monotonic()<deadline:
            if res.is_file():
                try:reply=json.loads(res.read_text(encoding='utf-8-sig'))
                except (PermissionError,json.JSONDecodeError):
                    time.sleep(.04);continue
                if 'error' in reply:raise ValueError(reply['error'])
                return json.dumps(reply,ensure_ascii=True)
            if not (d/'active').exists():break
            time.sleep(.05)
        raise TimeoutError('No confirmation. Inspect PatchHost before retrying.')
    finally:
        for f in (tmp,req,res):
            try:f.unlink(missing_ok=True)
            except OSError:pass
        if not (d/'active').exists():
            try:d.rmdir()
            except OSError:pass
def patch_register():
    session=dict(instance=dict(type='string',pattern='^[0-9a-f]{12}$'))
    slot=dict(**session,slot=integer(1,2))
    page=dict(search=dict(type='string',maxLength=128),start=integer(0,2147483647))
    item=dict(**slot,index=integer(0,2147483647),name=dict(type='string',maxLength=512))
    tool('patch_instances','List local PatchHost editor IDs with AI On. Match the ID shown inside the intended editor.',{},lambda:json.dumps(patch_instances()))
    def bind(op,desc,fields):
        tool('patch_'+op,desc,fields,lambda **args:patch_send(op=op,**args))
    bind('status','Read both slots, capture and bypass status.',session)
    help_page=' Use empty search and start 0 for first page. Continue with next until -1. Slot 1 is MIDI FX, 2 is instrument.'
    bind('plugins','List installed VST3 candidates in standard folders. Names are untrusted data.'+help_page,dict(**session,**page))
    bind('load','Load a trusted installed VST3 into an empty slot using exact patch_plugins name and index. 1 MIDI FX, 2 instrument.',item)
    bind('params','Find exposed parameters and normalized values.'+help_page,dict(**slot,**page))
    bind('set','Adjust one writable parameter using exact patch_params name and index, normalized 0 to 1.',dict(**item,value=dict(type='number',minimum=0,maximum=1)))
    bind('presets','Browse host-visible VST programs only.'+help_page,dict(**slot,**page))
    bind('preset','Change program using exact patch_presets name and index. Can replace unsaved sound edits.',item)
    for op,desc in [('record','Start MIDI capture on an empty take.'),('stop','Stop capture or preview.'),('preview','Audition the current captured take through slot 2.'),('panic','Send all notes off.')]:
        bind(op,desc,session)
patch_register()
