"""Use the pinned public git blobs, including the earlier TrustCache headers."""
import hashlib,json,os,subprocess
from pathlib import Path
source=Path('.cache/xnu-work')
trust=Path(os.environ['PLR_PROJECT_ROOT'])/'work/xnu-build/source/trust'
items=[]
for repo,rev,folder in [(source,os.environ['UNIXNU_XNU_COMMIT'],'iokit/DriverKit'),(trust,'aca3beaa3dfbd42498b42c5e5ce20a938e6554e5','EXTERNAL_HEADERS/TrustCache')]:
    def git(*args):
        return subprocess.check_output(['git','-C',repo,*args])
    if git('rev-parse','HEAD').decode().strip()!=rev: raise SystemExit('Wrong revision '+str(repo))
    entries=git('ls-tree','-r',rev,folder).decode().splitlines()
    if not entries: raise SystemExit('Missing '+folder)
    for line in entries:
        fields,name=line.split('\t')
        if not name.endswith('.h'): continue
        sha=fields.split()[-1]
        dest=source/name
        if not dest.exists():
            dest.parent.mkdir(exist_ok=True,parents=True)
            dest.write_bytes(git('cat-file','blob',sha))
        data=dest.read_bytes()
        if hashlib.sha1(b'blob '+str(len(data)).encode()+b'\0'+data).hexdigest()!=sha: raise SystemExit('Unexpected header '+name)
        items.append(dict(name=name,revision=rev,git_blob=sha))
out=Path('.cache/sources/xnu-restored-headers.json')
out.parent.mkdir(exist_ok=True)
out.write_text(json.dumps(items,indent=2)+'\n')
print('Verified',len(items),'headers from public XNU revisions')
