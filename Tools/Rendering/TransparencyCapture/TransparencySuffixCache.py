"""当前完整查询节点与驻留背景的只读解码；字段宽度来自唯一共享头。"""
import hashlib,math,re,struct
from pathlib import Path
EMPTY=0xffffffff
_header=(Path(__file__).resolve().parents[3]/'EngineAssets/Shaders/Transparency/TransparencyRecordLayout.h').read_text(encoding='utf-8-sig')
def _constant(name):return int(re.search(r'^#define\s+'+name+r'\s+(\d+)u',_header,re.M).group(1))
SUFFIX_ENTRY_WORDS=_constant('VANS_TRANSPARENCY_SUFFIX_ENTRY_WORDS')
SUFFIX_ENTRY_BYTES=SUFFIX_ENTRY_WORDS*4
SUFFIX_PARAMETER_WORDS=_constant('VANS_TRANSPARENCY_SUFFIX_PARAMETER_WORDS')
SUFFIX_HEAD_WORDS=_constant('VANS_TRANSPARENCY_SUFFIX_HEAD_WORDS')
class TransparencySuffixCache:
    def __init__(self,frame,reader):
        self.width,self.height,self.columns,self.tiles=frame[:4]
        self.offset,self.entry_capacity,self.page_offset=frame[16:19]
        assert self.offset and self.page_offset>=SUFFIX_PARAMETER_WORDS and self.entry_capacity
        self.start=(self.page_offset-SUFFIX_PARAMETER_WORDS)*4
        self.storage=reader(self.start,(self.offset+self.entry_capacity*SUFFIX_ENTRY_WORDS)*4-self.start)
        self.allocated,self.pixel_capacity=struct.unpack_from('<2I',self.storage)
        assert self.pixel_capacity and self.pixel_capacity%256==0 and self.allocated<=self.entry_capacity
        self.pages=struct.unpack_from('<'+str(self.tiles)+'I',self.storage,SUFFIX_PARAMETER_WORDS*4)
        self.used_pages=[p for p in self.pages if p!=EMPTY]
        assert self.used_pages==list(range(len(self.used_pages))) and len(self.used_pages)*256<=self.pixel_capacity
        heads_begin=(SUFFIX_PARAMETER_WORDS+self.tiles)*4
        begin=self.offset*4-self.start
        self.is_resident_background=begin==heads_begin
        assert self.is_resident_background or begin==heads_begin+self.pixel_capacity*SUFFIX_HEAD_WORDS*4
        self.heads=None if self.is_resident_background else self.storage[heads_begin:begin]
        self.records=self.storage[begin:]
        self.maximum_pixel_entries=0
        self.storage_digest=hashlib.sha256(self.storage).hexdigest()
        if self.is_resident_background:
            assert self.allocated==0 and self.entry_capacity==self.pixel_capacity
            self.digest=self.storage_digest
        else:
            digest=hashlib.sha256(struct.pack('<4I',self.width,self.height,self.pixel_capacity,self.entry_capacity))
            seen=set()
            for dense in range(self.pixel_capacity):
                entries=self._dense_indices(dense);self.maximum_pixel_entries=max(self.maximum_pixel_entries,len(entries))
                digest.update(struct.pack('<2I',dense,len(entries)))
                for entry in entries:
                    assert entry not in seen,'A suffix node belongs to more than one pixel'
                    seen.add(entry);digest.update(self.records[entry*SUFFIX_ENTRY_BYTES:entry*SUFFIX_ENTRY_BYTES+20])
            assert len(seen)==self.allocated,'Allocated suffix nodes are unreachable'
            self.digest=digest.hexdigest()
    def _dense(self,pixel):
        assert 0<=pixel<self.width*self.height
        x,y=pixel%self.width,pixel//self.width;page=self.pages[(y//16)*self.columns+x//16]
        return None if page==EMPTY else page*256+(y%16)*16+x%16
    def _dense_indices(self,dense):
        if self.is_resident_background:return []
        entry,count=struct.unpack_from('<2I',self.heads,dense*SUFFIX_HEAD_WORDS*4)
        if entry==EMPTY:return []
        assert 0<count<=self.allocated
        result=[];previous=None;seen=set()
        for _ in range(count):
            assert entry<self.allocated and entry not in seen,'Invalid or cyclic suffix link'
            seen.add(entry);key=struct.unpack_from('<2I',self.records,entry*SUFFIX_ENTRY_BYTES)
            assert EMPTY not in key and (previous is None or previous<key),'Suffix full keys are not strictly ordered'
            previous=key;result.append(entry)
            entry=struct.unpack_from('<I',self.records,entry*SUFFIX_ENTRY_BYTES+20)[0]
        assert entry==EMPTY,'Suffix count does not cover its complete chain'
        return result
    def physical_pixel_start(self,pixel):
        dense=self._dense(pixel)
        if dense is None:return None
        if self.is_resident_background:return dense
        entries=self._dense_indices(dense)
        return entries[0] if entries else None
    def background_sample(self,pixel):
        assert self.is_resident_background,'Surface nodes are not resident backgrounds'
        base=self.physical_pixel_start(pixel)
        if base is None:return None
        if struct.unpack_from('<2I',self.records,base*SUFFIX_ENTRY_BYTES)!=(EMPTY,EMPTY):return None
        color=struct.unpack_from('<3f',self.records,base*SUFFIX_ENTRY_BYTES+8)
        return color if all(math.isfinite(v) for v in color) else None
    def indices(self,pixel):
        dense=self._dense(pixel)
        return [] if dense is None else self._dense_indices(dense)
    def count(self,pixel):
        dense=self._dense(pixel)
        if dense is None or self.is_resident_background:return 0
        entry,count=struct.unpack_from('<2I',self.heads,dense*SUFFIX_HEAD_WORDS*4)
        return 0 if entry==EMPTY else count
    def physical_entry(self,pixel,layer=0):
        entries=self.indices(pixel)
        return entries[layer] if layer<len(entries) else None
    def entries(self,pixel):return [struct.unpack_from('<5I',self.records,i*SUFFIX_ENTRY_BYTES) for i in self.indices(pixel)]
    def nearest_bytes(self,pixel,layers=3):
        entries=self.indices(pixel)
        return b''.join(self.records[entries[i]*SUFFIX_ENTRY_BYTES:entries[i]*SUFFIX_ENTRY_BYTES+20] if i<len(entries) else bytes([255])*20 for i in range(layers))
