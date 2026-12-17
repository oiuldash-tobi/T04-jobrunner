import os,subprocess as sp,time,tempfile,shutil,pathlib,signal,concurrent.futures as cf,threading
P=pathlib.Path
q=P.cwd()
repo=P.home()/'T04-jobrunner'
now=time.monotonic
start=now()
lock=threading.Lock()
def log(*a):
 with lock:
  print(n,round(now()-start,6),*a,flush=True)
  with open(str(n)+'.log','a') as f: print('%.6f'%(now()-start),*a,file=f)
# Use absolute deadlines to keep client startup time inside each interval.
def until(t,d):time.sleep(max(0,t+d-now()))
def run(*cmd):
 t=now()
 p=sp.run(cmd,cwd=root,capture_output=True,timeout=15)
 u=now()
 log('start %.6f'%(t-start),cmd,'rc',p.returncode,p.stdout,p.stderr)
 return p.stdout.decode().strip()
ip=('127.0.0.1','5000')
def c(*a):return run('./client',*ip,*a)
def sub(s,d='10'):return c('submit',s,d)
def status(i):return c('status',i)
def pg(s):return run('pgrep','-xf',s)
procs=[]
def launch(tag,*args):
 with open(tag+'.raw','wb') as f:
  p=sp.Popen(args,cwd=root,stdout=f,stderr=sp.STDOUT,stdin=sp.PIPE)
 procs.append(p);log(tag,args,p.pid)
 return p
def pair(tag):
 global s,w
 s=launch(tag+'S','./server','5000')
 time.sleep(.15)
 w=launch(tag+'W','./worker',*ip,'1')
 if tag!='after':time.sleep(.15)
 log('poll',s.poll(),w.poll())
def sig(p,k=15):
 t=now();p.send_signal(k);log('signal',p.pid,k,t-start);return t
def wait(p,t):
 try:r=p.wait(timeout=2)
 except sp.TimeoutExpired:r=None
 log('exit',p.pid,r,'elapsed',now()-t);return r
def stop(p):
 if p.poll()==None:
  if wait(p,sig(p))==None:wait(p,sig(p,9))
def ps():return run('ps','-o','pid,ppid,stat,comm','--ppid',str(w.pid))
def fd():
 for p in (s,w):run('bash','-o','pipefail','-c',f'ls /proc/{p.pid}/fd | wc -l')
def batch(ids,t,limit):
 pending=set(ids)
 while pending and now()-t<limit:
  for i in list(pending):
   if status(i)==i+' DONE 0':pending.remove(i);log('done',i,now()-t)
  if pending:time.sleep(.15)
 log('pending',pending,'elapsed',now()-t)
def twelve(tag):
 a=now();i=sub('sleep 30','60');until(a,1)
 t=sig(w);log('from submit',t-a)
 r=wait(w,t);until(t,2);log('since TERM',now()-t)
 st=status(i);left=pg('sleep 30');children=ps()
 run('ps','-eo','pid,ppid,stat,comm','--sort=pid') if False else run('bash','-c',"ps -eo pid,ppid,stat,comm | awk '$3 ~ /^Z/'")
 b=sig(s);rc=wait(s,b);dt=now()-b
 fresh=launch(tag+'bind','./server','5000');log('since server TERM',now()-b)
 time.sleep(.2);ok=fresh.poll()==None and b'listening' in P(tag+'bind.raw').read_bytes()
 stop(fresh)
 return st==i+' KILLED SIGNAL 9' and not left and ' Z' not in children and r!=None and rc!=None and dt<=2 and ok
n=1
# Build the pinned revision in a temporary directory and keep results in the caller’s directory.
with tempfile.TemporaryDirectory() as tmp:
 root=P(tmp)
 try:
  assert not run('ss','-Hltn','sport = :5000')
  assert not pg('sleep 30') and not pg('sleep 100') and not pg('sleep 3')
  h=run('git','-C',str(repo),'rev-parse','HEAD')
  assert h=='6715394dd2dc2baf899fd6a844153734e3ac5466'
  run('git','-C',str(repo),'archive',h,'-o',str(root/'src.tar'))
  run('tar','xf','src.tar');run('make');bins=['server','worker','client'];run('ls','-l',*bins)
  main=root
  n=13;root=main/'fresh';root.mkdir()
  for x in bins:shutil.copy2(main/x,root/x)
  run('ls','-la');pair('before');t=now();A=sub('echo a');until(t,2);B=sub('sleep 4','20');u=now();C=sub('echo c');until(u,1)
  a=sig(s,9);b=sig(w);wait(s,a);wait(w,b)
  shutil.copy2(root/'jobs.log',q/'crash.journal')
  # Start timing immediately after the worker launches, without a readiness delay.
  pair('after');t=now();until(t,12);log('since pair ready',now()-t)
  for i in [A,B,C]:status(i)
  for i in [A,C]:c('fetch',i)
  D=sub('echo d');log(A,B,C,D);time.sleep(.25);stop(w);stop(s)
  shutil.copy2(root/'jobs.log',q/'after.journal')
 finally:
  for p in reversed(procs):stop(p)
  n='clean';root=P(tmp);run('make','clean');run('git','-C',str(repo),'status')
