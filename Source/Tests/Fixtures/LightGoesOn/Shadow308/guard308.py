"""Windows process identity evidence for system Python and RenderDoc's Python 3.6."""
import ctypes as c
from ctypes import wintypes as w
import json,os,re,time
from pathlib import Path
K=c.WinDLL('kernel32',use_last_error=True)
class Process(c.Structure):
    _fields_=[('size',w.DWORD),('usage',w.DWORD),('pid',w.DWORD),('heap',c.c_size_t),
              ('module',w.DWORD),('threads',w.DWORD),('parent',w.DWORD),('priority',w.LONG),
              ('flags',w.DWORD),('name',w.WCHAR*260)]
def api(name,ret,*args):
    f=getattr(K,name);f.restype=ret;f.argtypes=args;return f
snapshot=api('CreateToolhelp32Snapshot',w.HANDLE,w.DWORD,w.DWORD)
first=api('Process32FirstW',w.BOOL,w.HANDLE,c.POINTER(Process))
next_process=api('Process32NextW',w.BOOL,w.HANDLE,c.POINTER(Process))
open_process=api('OpenProcess',w.HANDLE,w.DWORD,w.BOOL,w.DWORD)
close=api('CloseHandle',w.BOOL,w.HANDLE)
image=api('QueryFullProcessImageNameW',w.BOOL,w.HANDLE,w.DWORD,w.LPWSTR,c.POINTER(w.DWORD))
times=api('GetProcessTimes',w.BOOL,w.HANDLE,*([c.POINTER(w.FILETIME)]*4))
pattern=re.compile(r'^(Forest.*|GameLauncher.*|Launcher.*|.*RenderDoc.*)\.exe$',re.I)
def table():
    handle=snapshot(2,0)
    if handle==c.c_void_p(-1).value:raise c.WinError(c.get_last_error())
    try:
        row=Process();row.size=c.sizeof(row);ok=first(handle,c.byref(row));rows={}
        while ok:
            rows[row.pid]=dict(pid=row.pid,ppid=row.parent,name=row.name)
            ok=next_process(handle,c.byref(row))
        if c.get_last_error()!=18:raise c.WinError(c.get_last_error())
        return rows
    finally:close(handle)
def identity(row):
    result=dict(row);handle=open_process(0x1000,False,row['pid'])
    if not handle:
        result['error']=c.get_last_error();return result
    try:
        n=w.DWORD(32768);path=c.create_unicode_buffer(n.value);t=[w.FILETIME() for _ in range(4)]
        if not image(handle,0,path,c.byref(n)) or not times(handle,*[c.byref(x) for x in t]):
            result['error']=c.get_last_error();return result
        result.update(path=path.value,createdFileTime=(t[0].dwHighDateTime<<32)|t[0].dwLowDateTime)
        return result
    finally:close(handle)
def inventory():
    return [identity(x) for x in table().values() if pattern.match(x['name'])]
def require_idle():
    active=inventory()
    if active:raise RuntimeError('Busy. No process stopped. '+repr(active))
def save(p,v):
    tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(v,indent=2),'utf8');tmp.replace(p)
def register(out,pid,exe):
    row=identity(table()[pid])
    if row['ppid']!=os.getpid() or 'error' in row or Path(row['path']).resolve()!=exe.resolve():
        raise RuntimeError('Cannot establish owned qrenderdoc identity '+repr(row))
    save(out/'owned-qrenderdoc.json',row)
def classify(rows,owner):
    root=Path(owner['path']).parent
    allowed={root/'renderdoccmd.exe',root/'x86/renderdoccmd.exe'}
    if owner not in rows:raise RuntimeError('Current qrenderdoc identity differs from launcher receipt')
    proven={owner['pid']:owner}
    changed=True
    while changed:
        changed=False
        for row in rows:
            parent=proven.get(row['ppid'])
            if row['pid'] in proven or not parent or 'error' in row:continue
            if Path(row['path']) not in allowed or row['name'].lower()!='renderdoccmd.exe':continue
            if row['createdFileTime']<parent['createdFileTime']:continue
            proven[row['pid']]=row;changed=True
    return dict(owner=owner,helpers=[v for k,v in proven.items() if k!=owner['pid']],
                blocked=[x for x in rows if x['pid'] not in proven],inventory=rows)
def exclusive_inside_qrenderdoc():
    out=Path(os.environ['SH308_OUT']);receipt=out/'owned-qrenderdoc.json'
    for _ in range(100):
        if receipt.exists():break
        time.sleep(.05)
    owner=json.loads(receipt.read_text('utf8'))
    if owner['pid']!=os.getpid():raise RuntimeError('Unexpected qrenderdoc PID')
    rows=inventory();save(out/'inside-inventory.json',rows)
    result=classify(rows,owner);save(out/'inside-guard.json',result)
    if result['blocked']:raise RuntimeError('Concurrent process. Nothing stopped. '+repr(result['blocked']))
    return result
def wait_helpers(out):
    """Wait only for proved helpers. Never terminate an unknown or recycled PID."""
    path=out/'inside-guard.json'
    known=json.loads(path.read_text('utf8'))['helpers'] if path.exists() else []
    samples=[]
    for _ in range(80):
        rows=inventory();remaining=[row for row in rows if row in known]
        samples.append(rows)
        if not remaining:break
        time.sleep(.25)
    save(out/'helper-exit.json',dict(samples=samples,stillOwned=remaining))
    return rows
