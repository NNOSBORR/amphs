"""Exercise the real PHP route + Bearer helper over HTTP against a temporary SQLite DB."""
import hashlib,json,os,socket,sqlite3,subprocess,tempfile,time,urllib.request,urllib.error
from pathlib import Path
root=Path(__file__).resolve().parent
site=Path(os.environ.get('SYNC_SITE_ROOT',r'C:/Users/mahir/Downloads/amphs.club/public_html'))
php=os.environ.get('SYNC_PHP',r'C:/xampp/php/php.exe')
payload=json.loads((root.parent/'build-clangcl/tests/synchronization_fixture.json').read_text())
with tempfile.TemporaryDirectory(prefix='amphs-sync-test-') as tmp:
 db=Path(tmp)/'test.sqlite';c=sqlite3.connect(db)
 c.executescript('''CREATE TABLE users(id INTEGER PRIMARY KEY,banned INTEGER,role TEXT,license_plan TEXT,license_expires_at INTEGER);
 CREATE TABLE menu_tokens(token_hash TEXT PRIMARY KEY,user_id INTEGER,expires_at INTEGER);
 CREATE TABLE synchronization_sessions(user_id INTEGER PRIMARY KEY,steam_id TEXT UNIQUE,badge INTEGER,loadout TEXT,expires_at INTEGER);''')
 for uid in range(1,5):
  c.execute('INSERT INTO users VALUES(?,?,?,?,?)',(uid,int(uid==3),'user','premium',9999999))
  c.execute('INSERT INTO menu_tokens VALUES(?,?,?)',(hashlib.sha256(f'test-{uid}'.encode()).hexdigest(),uid,1 if uid==4 else 9999999))
 c.commit();c.close()
 with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
 env=dict(os.environ,SYNC_TEST_DB=str(db),SYNC_SITE_ROOT=str(site))
 with (Path(tmp)/'server.log').open('w') as log:
  process=subprocess.Popen([php,'-S',f'127.0.0.1:{port}',str(root/'sync_api_fixture.php')],env=env,stdout=log,stderr=log,creationflags=0x08000000 if os.name=='nt' else 0)
  try:
   for _ in range(100):
    try:
     with socket.create_connection(('127.0.0.1',port),.1):break
    except OSError:time.sleep(.05)
   def call(user,body,now=100000):
    headers={'Content-Type':'application/json','X-Test-Time':str(now)}
    if user:headers['Authorization']=f'Bearer test-{user}'
    req=urllib.request.Request(f'http://127.0.0.1:{port}/api/synchronization.php',json.dumps(body).encode(),headers=headers)
    try:
     with urllib.request.urlopen(req,timeout=3) as reply:return reply.status,json.load(reply)
    except urllib.error.HTTPError as reply:return reply.code,json.load(reply)
   a,b='76561198000000001','76561198000000002'
   def packet(sid,roster):return dict(version=1,action='exchange',steam_id=sid,badge=True,roster=roster,loadout=payload)
   assert call(None,packet(a,[b]))[0]==401
   assert call(3,packet(a,[b]))[0]==401 # banned account
   assert call(4,packet(a,[b]))[0]==401 # expired token
   assert call(1,packet(a,[b]))==(200,dict(success=True,version=1,peers=[]))
   status,data=call(2,packet(b,[a]));assert status==200 and data['peers'][0]['loadout']==payload
   status,data=call(1,packet(a,[b]));assert data['peers'][0]['steam_id']==b
   assert data['peers'][0]['loadout']['ct']['5030']['p']==10018
   assert data['peers'][0]['loadout']['t']['5030']['p']==10019
   assert len(data['peers'][0]['loadout']['ct']['7']['st'])==5
   assert call(1,packet(a,[]))[1]['peers']==[] # roster isolation
   assert call(2,packet(a,[b]))[0]==409 # another active account cannot be overwritten
   bad=packet(b,[a]);bad['loadout']=json.loads(json.dumps(payload));bad['loadout']['ct']['7']['w']=-1
   assert call(2,bad)[0]==400
   bad=packet(b,[a]);bad['roster']=[1];assert call(2,bad)[0]==400
   bad=packet(b,[a]);bad['loadout']=json.loads(json.dumps(payload));bad['loadout']['ct']['7']['st'][1]['sl']=0
   assert call(2,bad)[0]==400
   assert call(2,dict(version=1,action='leave',steam_id=a))[0]==200
   assert call(2,packet(b,[a]))[1]['peers'][0]['steam_id']==a # leave is owner-scoped
   assert call(1,dict(version=1,action='leave',steam_id=a))[0]==200
   assert call(2,packet(b,[a]))[1]['peers']==[]
   assert call(1,packet(a,[b]),111000)[1]['peers']==[] # expired presence
   empty=packet(b,[a]);empty['badge']=False;empty['loadout']={'ct':{},'t':{}}
   assert call(2,empty,111000)[0]==200
   peer=call(1,packet(a,[b]),111000)[1]['peers'][0]
   assert peer['badge'] is False and peer['loadout']=={'ct':{},'t':{}}
   v2=packet(b,[a]);v2['version']=2;v2['loadout']=dict(payload,agents={'ct':5300,'t':5301})
   assert call(2,v2,111000)[0]==200
   old=call(1,packet(a,[b]),111000)[1]
   assert old['version']==1 and 'agents' not in old['peers'][0]['loadout']
   new=packet(a,[b]);new['version']=2
   result=call(1,new,111000)[1]
   assert result['version']==2 and result['peers'][0]['loadout']['agents']=={'ct':5300,'t':5301}
   v2['loadout']['agents']['t']=-1;assert call(2,v2,111000)[0]==400
   v2['loadout']['agents']['t']=5301;v2['loadout']['agents']['path']='unsafe';assert call(2,v2,111000)[0]==400
   # Sparse colors (edge WAF workaround) and optional accessories.
   sparse=packet(b,[a]);sparse['version']=2;sparse['loadout']=json.loads(json.dumps(payload))
   for s in sparse['loadout']['ct'].values():
    for c in ('c0','c1','c2','c3'):s.pop(c,None)
   sparse['loadout']['acc']={'h':2,'e':1,'hf':[1.5,5,0,1,10,-20,0],'ef':[1,1.5,0,0,0,0,0]}
   assert call(2,sparse,111000)[0]==200
   got=call(1,new,111000)[1]['peers'][0]['loadout']
   assert got['acc']['h']==2 and 'c0' not in got['ct']['7']
   assert 'acc' not in call(1,packet(a,[b]),111000)[1]['peers'][0]['loadout'] # v1 shape kept
   for bad_acc in ({'h':-1,'e':0,'hf':[1]*7,'ef':[1]*7},{'h':1,'e':0,'hf':[9]+[0]*6,'ef':[1]*7},{'h':1,'e':0,'hf':[1]*6,'ef':[1]*7},{'h':1,'e':0,'hf':[1]*7,'ef':[1]*7,'x':1}):
    b2=json.loads(json.dumps(sparse));b2['loadout']['acc']=bad_acc;assert call(2,b2,111000)[0]==400,bad_acc
   b2=json.loads(json.dumps(sparse));b2['loadout']['ct']['7']['c0']=-1;assert call(2,b2,111000)[0]==400
   print('Sparse colors and accessories passed')
   assert call(1,dict(version=2,action='leave',steam_id=a),111000)[1]['version']==2
   print('Protocol v2 agents, malformed IDs, v1 compatibility and leave passed')
   print('PHP HTTP integration: auth, two peers, exact IDs, five stickers, charms, colors, CT/T gloves, roster, conflict, leave, expiry and unequip passed')
  finally:process.terminate();process.wait(timeout=5)
