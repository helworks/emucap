"""Temporary overlay IO: preflight every target; anchored no-follow atomic writes."""
from pathlib import Path
import os,secrets,stat

class TemporaryOverlay:
    def __init__(self,root,source=None):
        self.root=Path(root).absolute().resolve()
        self.temporary=Path('/tmp').resolve()
        if self.root==self.temporary or not self.root.is_relative_to(self.temporary):
            raise SystemExit('overlay must use a dedicated directory under /tmp')
        if source is not None:
            source=Path(source).resolve()
            if source==self.root or source.is_relative_to(self.root) or self.root.is_relative_to(source):
                raise SystemExit('overlay must be disjoint from native source')
    def preflight(self,paths):
        for relative in paths:
            relative=Path(relative)
            if relative.is_absolute() or '..' in relative.parts:
                raise SystemExit('overlay relative path escapes its root')
            target=self.root/relative
            if not target.resolve().is_relative_to(self.root):
                raise SystemExit('overlay target resolves outside its root')
            cursor=self.root
            for part in relative.parts:
                cursor=cursor/part
                if cursor.is_symlink():raise SystemExit('overlay target/parent symlink is forbidden')
            if target.exists() and (not target.is_file() or target.stat().st_nlink!=1):
                raise SystemExit('overlay target must be one private regular file')
    def _parent(self,relative,create):
        # Traverse from /tmp with directory FDs, never follow a swapped symlink.
        # A renamed directory remains pinned; atomic replacement only changes
        # our anchored entry, never a symlink/hardlink destination's bytes.
        flags=os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW
        fd=os.open(self.temporary,flags)
        try:
            parts=(*self.root.relative_to(self.temporary).parts,*Path(relative).parts[:-1])
            for part in parts:
                try:next_fd=os.open(part,flags,dir_fd=fd)
                except FileNotFoundError:
                    if not create:os.close(fd);return None
                    try:os.mkdir(part,0o700,dir_fd=fd)
                    except FileExistsError:pass
                    next_fd=os.open(part,flags,dir_fd=fd)
                os.close(fd);fd=next_fd
            return fd
        except BaseException:
            os.close(fd);raise
    def read_optional(self,relative):
        self.preflight([relative]);fd=self._parent(relative,False)
        if fd is None:return None
        try:
            try:leaf=os.open(Path(relative).name,os.O_RDONLY|os.O_NOFOLLOW,dir_fd=fd)
            except FileNotFoundError:return None
            with os.fdopen(leaf,'r') as stream:
                info=os.fstat(stream.fileno())
                if not stat.S_ISREG(info.st_mode) or info.st_nlink!=1:
                    raise SystemExit('overlay input is not one private regular file')
                return stream.read()
        finally:os.close(fd)
    def commit(self,prepared):
        self.preflight(prepared) # ALL targets, before creating/writing any file.
        for relative,text in prepared.items():
            fd=self._parent(relative,True);name='.emucap-'+secrets.token_hex(16)
            try:
                leaf=os.open(name,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600,dir_fd=fd)
                with os.fdopen(leaf,'w') as stream:stream.write(text)
                os.replace(name,Path(relative).name,src_dir_fd=fd,dst_dir_fd=fd)
            finally:
                try:os.unlink(name,dir_fd=fd)
                except FileNotFoundError:pass
                os.close(fd)
