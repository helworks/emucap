#!/usr/bin/env python3
"""Freeze generation-owned input config; execute only an explicit compiled ABI.

Run AFTER the static/HLE wrappers have prepared the original generated config.
This module never edits that file, the SDK or a profile seal. Runtime receipts
come from the actual Native selector/Creator/worker, not this preparer.
"""
from pathlib import Path
import argparse,hashlib,json,os,re,secrets,stat,sys

PROFILE='digital-v1'
NOUSB_PROFILE='digital-nousb-v1'
MODE_ENV='EMUCAP_RPCS3_PRIVATE_INPUT_MODE'
PROFILES=(PROFILE,NOUSB_PROFILE)
def runtime_abi(profile):
    if profile not in PROFILES:raise ValueError('unknown private input mode')
    return 'emucap-private-input-before-backup-nousb-v1' if profile==NOUSB_PROFILE else 'emucap-private-input-before-backup-v1'
def selector_abi(profile):
    if profile not in PROFILES:raise ValueError('unknown private input mode')
    return 'before-backup-static-seal-nousb-v1' if profile==NOUSB_PROFILE else 'before-backup-and-static-seal-v1'
LIMIT=1024*1024
IO={'Keyboard':'"Null"','Mouse':'"Null"','Move':'"Null"','Mouse-based gyro enabled':'false'}
# Virtual console identity: ASCII EMUCAP-INPUT-001, 16 nonzero bytes. Selected
# in config_override before Guest birth; never substituted at capture/reseal.
IDENTITY={'System Name':'RPCS3-EMUCAP','Console PSID':'0x454D554341502D494E5055542D303031'}
INPUT={f'Player {i} Input':{'Handler':'Null','Device':'Null','Buddy Device':''} for i in range(1,8)}
INPUT_BYTES=(json.dumps(INPUT,ensure_ascii=False,indent=2)+'\n').encode()
IO_BYTES=(json.dumps({'Keyboard':'Null','Mouse':'Null','Move':'Null','Mouse-based gyro enabled':False},indent=2)+'\n').encode()
FILES=('emucap-rpcs3.yml','input-config.yml','io-policy.yml')
FLAGS=('LLVM Precompilation','SPU Cache','PPU Profiler','SPU Profiler','PPU Debug','SPU Debug','PPU Calling History')

def digest(data):return hashlib.sha256(data).hexdigest()

def _unique(pairs):
    result={}
    for key,value in pairs:
        if key in result:raise ValueError('duplicate manifest key')
        result[key]=value
    return result

def _directory(path):
    path=Path(path).absolute()
    if '..' in path.parts:raise ValueError('generation path traversal')
    # Permit the operating system's standard /tmp and /var aliases on macOS.
    for parent in (path,*path.parents):
        if parent not in (Path('/tmp'),Path('/var')) and parent.is_symlink():
            raise ValueError('generation root/ancestor alias')
    root=path.resolve(strict=True)
    sdk=Path(__file__).resolve().parents[4]/'emucap/adapters/rpcs3/work'
    if root==sdk or root.is_relative_to(sdk) or sdk.is_relative_to(root):
        raise ValueError('generation must be separate from source/cache')
    fd=os.open(root,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
    return root,fd

def _read_at(rootfd,relative):
    relative=Path(relative)
    if relative.is_absolute() or not relative.parts or '..' in relative.parts:raise ValueError('unsafe config path')
    parent=os.dup(rootfd)
    try:
        for part in relative.parts[:-1]:
            nextfd=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
            os.close(parent);parent=nextfd
        fd=os.open(relative.name,os.O_RDONLY|os.O_NOFOLLOW,dir_fd=parent)
        try:
            info=os.fstat(fd)
            if not stat.S_ISREG(info.st_mode) or info.st_nlink!=1 or info.st_size>LIMIT:
                raise ValueError('config is not one bounded private regular file')
            data=bytearray()
            while True:
                block=os.read(fd,min(65536,LIMIT+1-len(data)))
                if not block:break
                data.extend(block)
                if len(data)>LIMIT:raise ValueError('oversized config')
            if len(data)!=os.fstat(fd).st_size:raise ValueError('config changed during read')
            return bytes(data)
        finally:os.close(fd)
    finally:os.close(parent)

def _select_io(raw):
    text=raw.decode('utf-8')
    if not text.endswith('\n') or any(c in text for c in ('\0','\r','\t')):
        raise ValueError('unsupported generated YAML bytes')
    required=('Core:\n','  PPU Decoder: Interpreter (static)\n','  SPU Decoder: Interpreter (static)\n',
              *('  '+field+': false\n' for field in FLAGS))
    if any(text.count(value)!=1 for value in required):raise ValueError('static profile preparation missing/divergent')
    lines=text.splitlines(keepends=True);sections={};current=None;children={}
    for index,line in enumerate(lines):
        if not line.strip() or line.lstrip().startswith('#'):continue
        if not line.startswith(' '):
            match=re.fullmatch(r'([A-Za-z][A-Za-z0-9 /_-]*):\s*\n',line)
            if not match or match[1] in sections:raise ValueError('unknown/duplicate generated YAML root')
            current=match[1];sections[current]=index;children[current]=set()
        elif current is None:raise ValueError('generated YAML has no root')
        elif line.startswith('  ') and not line.startswith('   '):
            match=re.match(r'  ([A-Za-z][A-Za-z0-9 /()_-]*):',line)
            if not match or match[1] in children[current]:raise ValueError('unknown/duplicate generated YAML field')
            children[current].add(match[1])
    if 'Input/Output' not in sections:
        return raw+('Input/Output:\n'+''.join(f'  {key}: {value}\n' for key,value in IO.items())).encode()
    start=sections['Input/Output'];end=min((i for i in sections.values() if i>start),default=len(lines));seen=set()
    for line in lines[start+1:end]:
        if not line.strip() or line.lstrip().startswith('#'):continue
        match=re.fullmatch(r'  ([A-Za-z][A-Za-z0-9 /()_-]*): (.+)\n',line)
        if not match or match[1] in seen:raise ValueError('invalid/duplicate IO config')
        key,value=match.groups();seen.add(key)
        if key in IO and value!=IO[key]:raise ValueError('divergent private IO field '+key)
    additions=''.join(f'  {key}: {value}\n' for key,value in IO.items() if key not in seen)
    return ''.join(lines[:end]).encode()+additions.encode()+''.join(lines[end:]).encode()

def _select_main(raw):
    selected=_select_io(raw);lines=selected.decode('utf-8').splitlines(keepends=True)
    if 'System:\n' not in lines:
        return selected+('System:\n'+''.join(f'  {key}: {value}\n' for key,value in IDENTITY.items())).encode()
    start=lines.index('System:\n');end=next((i for i in range(start+1,len(lines))
        if lines[i].strip() and not lines[i].startswith((' ','#'))),len(lines));seen=set()
    for line in lines[start+1:end]:
        for key,expected in IDENTITY.items():
            if line.startswith('  '+key+':'):
                if key in seen or line!='  '+key+': '+expected+'\n':
                    raise ValueError('divergent explicit virtual identity '+key)
                seen.add(key)
    additions=''.join(f'  {key}: {value}\n' for key,value in IDENTITY.items() if key not in seen)
    return ''.join(lines[:end]).encode()+additions.encode()+''.join(lines[end:]).encode()

def prepare(argv,generation,profile=PROFILE):
    if profile not in PROFILES:raise ValueError('unknown private input mode')
    argv=list(argv)
    if argv.count('--config')!=1 or any(arg.startswith('--config=') for arg in argv):
        raise ValueError('exactly one generated --config required')
    index=argv.index('--config')+1
    if index==len(argv):raise ValueError('missing generated --config value')
    root,fd=_directory(generation);childfd=None;name=None
    try:
        path=Path(argv[index]).absolute()
        if path.name!='emucap-rpcs3.yml':raise ValueError('unexpected generated config name')
        try:relative=path.relative_to(Path(generation).absolute())
        except ValueError:relative=path.relative_to(root)
        raw=_read_at(fd,relative);selected=_select_main(raw)
        # Everything above is validated before creating any generation artifact.
        name='private-input-v1-'+secrets.token_hex(12);os.mkdir(name,0o700,dir_fd=fd)
        childfd=os.open(name,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd);bundle=root/name
        payload={'emucap-rpcs3.yml':selected,'input-config.yml':INPUT_BYTES,'io-policy.yml':IO_BYTES}
        argv[index]=str(bundle/'emucap-rpcs3.yml')
        manifest={'schema':1,'profile':profile,'generation':str(root),'bundle':str(bundle),
            'original_config_sha256':digest(raw),'argv':argv,
            'files':{key:{'sha256':digest(value),'length':len(value)} for key,value in payload.items()},
            'selector_abi':selector_abi(profile),'source_wired':False,
            'native_bootstrap_proven':False,'admission_supported':False}
        payload['manifest.json']=(json.dumps(manifest,sort_keys=True,indent=2)+'\n').encode()
        if _read_at(fd,relative)!=raw:raise ValueError('generated source config changed before freeze')
        for key,value in payload.items():
            out=os.open(key,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o400,dir_fd=childfd)
            with os.fdopen(out,'wb') as stream:stream.write(value)
        identity=os.fstat(fd);current=root.stat()
        if (identity.st_dev,identity.st_ino)!=(current.st_dev,current.st_ino):raise ValueError('generation identity changed')
        verify(bundle)
        return {'bundle':str(bundle),'argv':argv,'environment':{
            'EMUCAP_RPCS3_PRIVATE_INPUT':profile,
            'EMUCAP_RPCS3_PRIVATE_INPUT_MANIFEST':str(bundle/'manifest.json')}}
    except BaseException:
        if childfd is not None:
            for key in (*FILES,'manifest.json'):
                try:os.unlink(key,dir_fd=childfd)
                except FileNotFoundError:pass
            os.close(childfd);childfd=None
            os.rmdir(name,dir_fd=fd)
        raise
    finally:
        if childfd is not None:os.close(childfd)
        os.close(fd)

def verify(bundle):
    bundle,fd=_directory(bundle)
    try:
        manifest=json.loads(_read_at(fd,'manifest.json'),object_pairs_hook=_unique)
        expected={'schema','profile','generation','bundle','original_config_sha256','argv','files','selector_abi',
                  'source_wired','native_bootstrap_proven','admission_supported'}
        if set(manifest)!=expected or manifest['schema']!=1 or manifest['profile'] not in PROFILES:
            raise ValueError('unknown input manifest')
        if manifest['bundle']!=str(bundle) or Path(manifest['generation'])!=bundle.parent:
            raise ValueError('generation/bundle identity mismatch')
        if manifest['selector_abi']!=selector_abi(manifest['profile']) or any(
            manifest[key] is not False for key in ('source_wired','native_bootstrap_proven','admission_supported')):
            raise ValueError('unproven Native capability in preparation manifest')
        if set(manifest['files'])!=set(FILES):raise ValueError('missing/unknown input files')
        payload={name:_read_at(fd,name) for name in FILES}
        for name,data in payload.items():
            if manifest['files'][name]!={'sha256':digest(data),'length':len(data)}:raise ValueError('divergent frozen bytes '+name)
        if payload['input-config.yml']!=INPUT_BYTES or payload['io-policy.yml']!=IO_BYTES:
            raise ValueError('divergent private input policy')
        if _select_main(payload['emucap-rpcs3.yml'])!=payload['emucap-rpcs3.yml']:
            raise ValueError('incomplete frozen IO config')
        argv=manifest['argv']
        if (not isinstance(argv,list) or not all(isinstance(arg,str) for arg in argv) or argv.count('--config')!=1 or
            any(arg.startswith('--config=') for arg in argv)):
            raise ValueError('invalid frozen argv')
        i=argv.index('--config')+1
        if i==len(argv) or argv[i]!=str(bundle/'emucap-rpcs3.yml'):raise ValueError('divergent frozen --config')
        return manifest
    finally:os.close(fd)

def execute(bundle,executable,expected_sha=None,binding=None,binding_sha=None):
    manifest=verify(bundle)
    if not expected_sha or not binding or not binding_sha:
        raise RuntimeError('private pre-seal Native selector not wired to an explicit compiler receipt; execution unavailable')
    path=Path(binding).absolute();_,proof_fd=_directory(path.parent)
    try:proof_raw=_read_at(proof_fd,path.name)
    finally:os.close(proof_fd)
    proof=json.loads(proof_raw,object_pairs_hook=_unique)
    if (digest(proof_raw)!=binding_sha or proof.get('schema')!=1 or proof.get('private_input') is not True or
        proof.get('sdk_only') is not False or proof.get('admission_supported') is not False or
        proof.get('runtime_abi')!=runtime_abi(manifest['profile']) or
        (manifest['profile']==NOUSB_PROFILE and proof.get('private_nousb') is not True) or proof.get('binary_sha256')!=expected_sha):
        raise ValueError('missing/divergent compiled private input binding')
    executable=Path(executable).absolute()
    fd=os.open(executable,os.O_RDONLY|os.O_NOFOLLOW)
    try:
        info=os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink!=1 or not info.st_mode&0o111:
            raise ValueError('Native executable is not a private executable regular file')
        with os.fdopen(os.dup(fd),'rb') as stream:actual=hashlib.file_digest(stream,'sha256').hexdigest()
        if actual!=expected_sha:raise ValueError('Native executable differs from compiled binding')
        os.lseek(fd,0,os.SEEK_SET)
        environment=dict(os.environ,EMUCAP_RPCS3_PRIVATE_INPUT=manifest['profile'],
            EMUCAP_RPCS3_PRIVATE_INPUT_MANIFEST=str(Path(bundle).absolute()/'manifest.json'))
        # Execute the verified open object, avoiding a path replacement between
        # hashing and exec. Linux Native is the selected runtime target.
        if os.execve not in os.supports_fd:raise RuntimeError('verified fd execution unsupported on this host')
        os.execve(fd,[str(executable),*manifest['argv']],environment)
    finally:os.close(fd)

if __name__=='__main__':
    if len(sys.argv)>1 and sys.argv[1] not in ('prepare','verify'):
        staged=prepare(sys.argv[1:],os.environ['EMUCAP_GENERATION_HOME'],os.environ.get(MODE_ENV,PROFILE))
        execute(staged['bundle'],os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_NATIVE_EXE'],
            os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_NATIVE_SHA256'],
            os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_BINDING'],os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_BINDING_SHA256'])
        raise SystemExit('Native fd exec unexpectedly returned')
    parser=argparse.ArgumentParser();parser.add_argument('mode',choices=('prepare','verify'))
    parser.add_argument('--profile',choices=PROFILES,default=PROFILE)
    parser.add_argument('path',type=Path);parser.add_argument('native_argv',nargs=argparse.REMAINDER)
    args=parser.parse_args()
    result=prepare(args.native_argv[1:] if args.native_argv[:1]==['--'] else args.native_argv,args.path,args.profile) if args.mode=='prepare' else verify(args.path)
    print(json.dumps(result,indent=2))
