#!/usr/bin/env python3
"""Raw-only NativeNull startup: fixed virtual identity, no private input mode."""
from pathlib import Path
import hashlib,importlib.util,json,os,stat,sys
sys.dont_write_bytecode=True
EXP=Path(__file__).resolve().parents[1]/'experimental'
spec=importlib.util.spec_from_file_location('raw_identity_io',EXP/'private-input-profile-exec.py')
io=importlib.util.module_from_spec(spec);spec.loader.exec_module(io)

def prepare(argv,generation):
    argv=list(argv)
    if argv.count('--config')!=1 or any(x.startswith('--config=') for x in argv):raise ValueError('one actual config required')
    index=argv.index('--config')+1
    root,fd=io._directory(generation)
    try:
        path=Path(argv[index]).absolute();relative=path.relative_to(root)
        if path.name!='emucap-rpcs3.yml':raise ValueError('unexpected generated config')
        raw=io._read_at(fd,relative)
        io._select_io(raw) # Validate fresh static generated shape; discard IO selection.
        if b'\nSystem:' in raw or raw.startswith(b'System:'):raise ValueError('Raw fixture requires fresh unassigned System identity')
        selected=raw+('System:\n'+''.join(f'  {k}: {v}\n' for k,v in io.IDENTITY.items())).encode()
        name='raw-spu-lease-startup.yml'
        out=os.open(name,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o400,dir_fd=fd)
        with os.fdopen(out,'wb') as stream:stream.write(selected)
        argv[index]=str(root/name)
        proof={'schema':1,'scope':'Raw-only NativeNull; not full input profile','identity':io.IDENTITY,
            'source_sha256':io.digest(raw),'selected_sha256':io.digest(selected),'private_input_enabled':False,'full_admission':False}
        out=os.open('raw-spu-lease-startup.json',os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o400,dir_fd=fd)
        with os.fdopen(out,'w') as stream:json.dump(proof,stream,indent=2);stream.write('\n')
        return argv
    finally:os.close(fd)

def execute(argv,generation,binary,expected,binding,binding_sha):
    if os.environ.get('EMUCAP_RPCS3_PRIVATE_INPUT') is not None:raise ValueError('Raw-only fixture must not activate private input')
    proof_bytes=Path(binding).read_bytes();proof=json.loads(proof_bytes)
    if (io.digest(proof_bytes)!=binding_sha or proof.get('binary_sha256')!=expected or
        proof.get('raw_spu_lease') is not True or proof.get('private_input') is not False or
        proof.get('sdk_only') is not False or proof.get('admission_supported') is not False):
        raise ValueError('Raw-only binary binding differs')
    fd=os.open(binary,os.O_RDONLY|os.O_NOFOLLOW)
    try:
        info=os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or info.st_nlink!=1:raise ValueError('unsafe Raw binary')
        with os.fdopen(os.dup(fd),'rb') as stream:actual=hashlib.file_digest(stream,'sha256').hexdigest()
        if actual!=expected:raise ValueError('Raw executable changed')
        selected=prepare(argv,generation);os.lseek(fd,0,os.SEEK_SET)
        if os.execve not in os.supports_fd:raise RuntimeError('fd exec unavailable')
        os.execve(fd,[str(binary),*selected],dict(os.environ))
    finally:os.close(fd)

if __name__=='__main__':
    execute(sys.argv[1:],os.environ['EMUCAP_GENERATION_HOME'],os.environ['EMUCAP_RAW_NATIVE_EXE'],
        os.environ['EMUCAP_RAW_NATIVE_SHA256'],os.environ['EMUCAP_RAW_BINDING'],os.environ['EMUCAP_RAW_BINDING_SHA256'])
