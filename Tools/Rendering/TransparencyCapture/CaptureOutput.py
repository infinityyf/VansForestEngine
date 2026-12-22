"""保留记录的传输解码，以及共用颜色附件输出事件的只读审计。"""
import struct
import re
import hashlib
from pathlib import Path

def pipeline_bindings(controller,rd,actions,should_inspect=None):
    """Track all binds, with optional draw/dispatch filtering before replaying examples."""
    structured=controller.GetStructuredFile();bound={}
    keys={'graphics':{},'compute':{}};examples={'graphics':{},'compute':{}}
    for action in actions:
        command=None
        for event in action.events:
            chunk=structured.chunks[event.chunkIndex];buffer=chunk.FindChild('commandBuffer')
            if buffer is None:continue
            command=buffer.AsResourceId()
            if chunk.name=='vkBeginCommandBuffer':
                bound.pop((command,0),None);bound.pop((command,1),None)
            elif chunk.name=='vkCmdBindPipeline':
                point=chunk.FindChild('pipelineBindPoint');pipeline=chunk.FindChild('pipeline')
                if point is not None and pipeline is not None:bound[(command,point.AsInt())]=pipeline.AsResourceId()
        for name,flag,point in [('graphics',rd.ActionFlags.Drawcall,0),('compute',rd.ActionFlags.Dispatch,1)]:
            if action.flags&flag and (should_inspect is None or should_inspect(name,action)):
                key=bound.get((command,point),('unknown',action.eventId))
                keys[name][action.eventId]=key;examples[name].setdefault(key,action)
    metadata={'graphics':{},'compute':{}}
    for name,stage in [('graphics',rd.ShaderStage.Fragment),('compute',rd.ShaderStage.Compute)]:
        for key,action in examples[name].items():
            controller.SetFrameEvent(action.eventId,False);pipe=controller.GetPipelineState();reflection=pipe.GetShaderReflection(stage)
            metadata[name][key]=dict(readonly={v.name for v in reflection.readOnlyResources} if reflection else set(),
                readwrite={v.name for v in reflection.readWriteResources} if reflection else set(),
                constants={v.name for v in reflection.constantBlocks} if reflection else set(),
                shader=pipe.GetShader(stage),module_sha256=hashlib.sha256(bytes(reflection.rawBytes)).hexdigest() if reflection else None)
    return keys,metadata


def resolve_state_words(source_root):
    header=Path(source_root)/'EngineAssets/Shaders/Transparency/TransparencyRecordLayout.h'
    match=re.search(r'#define\s+VANS_TRANSPARENCY_RESOLVE_STATE_WORDS\s+(\d+)u',header.read_text(encoding='utf-8-sig'))
    assert match,'Missing current shared resolve-state size'
    return int(match.group(1))


def surface_transmission(record):
    b,_=struct.unpack('<2e',struct.pack('<I',record[7]))
    return (*struct.unpack('<2e',struct.pack('<I',record[6])),b)


def attachment_events(controller,rd,actions):
    result=[]
    for action in actions:
        if not action.flags & rd.ActionFlags.Drawcall or action.numIndices!=3:
            continue
        controller.SetFrameEvent(action.eventId,False)
        reflection=controller.GetPipelineState().GetShaderReflection(rd.ShaderStage.Fragment)
        if reflection and any(b.name.startswith('TransparencyResolveConstants') for b in reflection.constantBlocks) and any('metadata' in v.name.lower() for v in list(reflection.readOnlyResources)+list(reflection.readWriteResources)):
            mode=struct.unpack_from('<8I',bytes(controller.GetVulkanPipelineState().pushconsts))[7]
            assert mode==len(result)%2,'Shared attachment composition modes are out of order'
            blends=controller.GetPipelineState().GetColorBlends()
            assert len(blends)==1,'Shared output must use the existing single color attachment'
            blend=blends[0]
            assert blend.enabled==bool(mode),'Shared attachment blending state does not match its mode'
            if mode:
                for channel in [blend.colorBlend,blend.alphaBlend]:
                    assert channel.source==rd.BlendMultiplier.One and channel.destination==rd.BlendMultiplier.InvSrcAlpha
                    assert channel.operation==rd.BlendOperation.Add
            result.append(action.eventId)
    assert result and len(result)%2==0,'Missing complete shared attachment output pairs'
    return result


def output_after(events,resolve_event):
    remaining=[event for event in events if event>resolve_event]
    assert len(remaining)>=2,'Resolve has no complete shared attachment output'
    return remaining[1]
