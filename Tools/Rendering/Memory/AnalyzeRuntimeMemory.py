"""只读核对当前纹理产物和已保存的原生显存证据；不生成生产资源计划。

纹理 census 是项目库清单，不是 GPU 可见集或运行时依赖闭包。容量推导和
VMA 实测分别输出；重复项只在同 inputKey 候选上再验证 SHA256 payload。
"""
from __future__ import annotations

import argparse
import collections
import datetime
import hashlib
import json
import pathlib
import re
import struct
import subprocess

FORMATS = {1: ("BC3", 4, 16), 2: ("RGBA8", 1, 4), 3: ("R8", 1, 1),
           4: ("RG8", 1, 2), 5: ("BC1", 4, 8), 6: ("BC4", 4, 8), 7: ("BC5", 4, 16)}


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def save(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def artifact(path):
    with path.open("rb") as f:
        header = f.read(64)
        assert header[:12] == b"FOREST_TEX\0\0", path
        fmt, width, height, count = struct.unpack_from("<IIII", header, 12)
        key, table, offset, size = struct.unpack_from("<QQQQ", header, 32)
        assert fmt in FORMATS and 0 < count <= 32, path
        assert table >= 64 and table + count * 24 <= offset and offset + size <= path.stat().st_size, path
        f.seek(table)
        mips = [struct.unpack("<IIQQ", f.read(24)) for _ in range(count)]
    w, h, end = width, height, 0
    _, block, stride = FORMATS[fmt]
    for mw, mh, mo, ms in mips:
        assert (mw, mh) == (w, h) and mo == (end + 3) // 4 * 4, path
        assert ms == ((w + block - 1) // block) * ((h + block - 1) // block) * stride, path
        end = mo + ms
        w, h = max(1, w // 2), max(1, h // 2)
    assert end == size, path
    expected = max(width, height).bit_length()
    return dict(format=FORMATS[fmt][0], width=width, height=height, mipCount=count,
                completeMipChain=count == expected, inputKey=key, dataOffset=offset,
                payloadBytes=size, mips=mips)


def selected(mips, cap):
    return next((i for i, (w, h, _, _) in enumerate(mips) if not cap or max(w, h) <= cap), len(mips))


def group_rows(rows, field):
    groups = {}
    for row in rows:
        key = str(row[field])
        out = groups.setdefault(key, dict(count=0, residentPayloadBytes=0, fullPayloadBytes=0))
        out["count"] += 1
        out["residentPayloadBytes"] += row["residentPayloadBytes"]
        out["fullPayloadBytes"] += row["fullPayloadBytes"]
    return groups


def gi_formulas(evidence, scene, out):
    """当前 ABI 的逻辑容量复算；aggregate 是实测，owner 不是命名分配实测。"""
    data = read(evidence/"FormalPlay02/events/gi_event_report.json")["metadata"]
    gi, rendering = data["gi"], data["rendering"]
    assert gi["requestedMode"] == "fixedWorldDDGI" and not gi["fullAngularScreenReference"]
    assert not gi["splitReconstruction"] and len(gi["regions"]) == 1
    w, h = rendering["renderWidth"], rendering["renderHeight"]
    settings = read(scene)["settings"]["globalIllumination"]
    assert settings["world"]["maxBricks"] == 6144, "Formula ABI: current 6144-brick policy required"
    slots = gi["regions"][0]["slotCapacity"]
    log = (evidence/"FormalPlay02/stdout.log").read_text(encoding="utf-8-sig", errors="replace")
    leaf, node, parent = re.findall(r'\[GILayout\] leaves=(\d+) nodes=(\d+).*parentCells=(\d+)',log)[-1]
    leaves, nodes, parents = map(int,(leaf,node,parent))
    rw,rh = map(int,re.findall(r'\[GIReceiverVisibility\] cache=(\d+)x(\d+)',log)[-1])
    world = int(re.findall(r'\[GIWorld\] enabled bufferCapacityBytes=(\d+)',log)[-1])
    side = 1
    while side**3 < slots: side += 1
    depth = (slots + side*side-1)//(side*side)
    assert re.findall(r'\[GIWorld\] global voxel instances=.*height=(\d+)x(\d+)',log)[-1] == ('4096','4096')
    geometry = slots*400*48
    region_parts = dict(geometryStreams=geometry, geometryIdentity=slots*48,
        irradianceAtlas=slots*7*7*8, visibilityAtlas=slots*12*12*8, radianceAtlas=slots*12*12*8,
        stateThreeCopies=slots*48*3, queueControl=slots*48,
        rayTracingResult3D=side*side*depth*8, workAndFeedback=128+64*32+64*16,
        lightingMetadataExcluded=True)
    region = sum(v for v in region_parts.values() if type(v) is int)
    scratch_parts = dict(rayArena=204800*(4+5*8), demandNodeLevels=nodes*4)
    count=slots
    for _ in range(4):
        count=(count+31)//32
        scratch_parts["availability"] = scratch_parts.get("availability",0)+count*4
    scratch = sum(scratch_parts.values())
    receiver_parts = dict(visibilityHistory=2*(16+rw*rh*112), bias=16+rw*rh*32,
        anchors=rw*rh*4, work=16+(131072+(131072-16384))*8)
    receiver = sum(receiver_parts.values())
    cw,ch=(w+15)//16,(h+15)//16
    # direct31 分支，image 清单是所有权并非帧复制；历史 A/B 只计一次各自。
    ssgi_parts = dict(result=w*h*8, filter=w*h*8, temporalAB=w*h*8*2,
        momentsAB=w*h*4*2, surfaceHistoryAB=w*h*16*2, atrous=w*h*8,
        guideAB=cw*ch*16*4*2, probeSurface=cw*ch*8,
        identityAB=cw*ch*4*2, partitionRadiance=cw*ch*32*8, partitionLeaves=cw*ch*32*4)
    demand = 2*(16+w*h*4)
    ambient = 3*16*8*16*8
    previews = 12*side*side*16
    static_layout_lower = nodes*32+leaves*64+gi["regions"][0]["logical"]*32+parents*64
    known = region+scratch+receiver+world+sum(ssgi_parts.values())+ambient+previews+demand
    result=dict(date=datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).date().isoformat(), status="LOGICAL_RECONSTRUCTION_WITH_EXPLICIT_RESIDUAL",
        scope="Native metadata/counts plus current ABI formulas. Saved exports contain aggregate GI allocation only; owner VMA bytes remain unmeasured",
        nativeActiveAllocationBytes=gi["activeAllocationBytes"], nativeRetiredAllocationBytes=gi["retiredAllocationBytes"],
        inputs=dict(render=[w,h],receiver=[rw,rh],physicalSlots=slots,logicalProbes=gi["regions"][0]["logical"],
            leaves=leaves,nodes=nodes,parentCells=parents,maxProbeUpdates=64,scratchRayCapacity=204800),
        owners=[dict(owner="probes.regions[0]",logicalBytesExcludingSmallMetadata=region,parts=region_parts),
            dict(owner="probes.world",logicalBytes=world,method="Native log bufferCapacityBytes, not VMA allocation"),
            dict(owner="probes.frameScratch",logicalBytes=scratch,parts=scratch_parts),
            dict(owner="receiver",logicalBytes=receiver,parts=receiver_parts),
            dict(owner="ssgi",imagePayloadBytes=sum(ssgi_parts.values()),parts=ssgi_parts,
                optionalDefaultCompactDemandListBytes=demand,smallUniformReadbackBytesUncounted=True),
            dict(owner="ambientSky",imagePayloadBytes=ambient,smallUniformBytesUncounted=True),
            dict(owner="probes.previews",imagePayloadBytes=previews,conditional="GetPreviewRegion selects current 29x29 storage XY"),
            dict(owner="probes.shared",staticTopologyPerCopyLowerBoundBytes=static_layout_lower,
                missing="Roots, hash capacity, shared stencil count, residency data, small shared buffers, actual allocation alignment")],
        aggregateMinusReconstructedBytes=gi["activeAllocationBytes"]-known,
        residualMeaning="Shared resources + alignment + excluded small buffers; not a measured owner allocation. Compact list flag assumed default on",
        nonAdditiveSavings=dict(geometry48to32=slots*400*16,geometry48to24=slots*400*24,
            immutableLayoutOneCopyLowerBound=static_layout_lower,
            deriveHeightLevel0=(4096+1)**2*8,emptyDynamicBricks=6144*512*8,
            heightFloatToPackedH16=4096*4096*2),
        acceptance="No savings implemented; every inferred owner must be replaced by native named allocation export before implementation acceptance")
    save(out/"gi_owner_formulas.json",result)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--project", type=pathlib.Path, required=True)
    p.add_argument("--engine", type=pathlib.Path, required=True)
    p.add_argument("--editor", type=pathlib.Path, required=True)
    p.add_argument("--evidence", type=pathlib.Path, required=True)
    p.add_argument("--output", type=pathlib.Path, required=True)
    a = p.parse_args()
    project, engine, evidence, out = (v.resolve() for v in (a.project, a.engine, a.evidence, a.output))
    # 输出目录不得指向资产或导入缓存，避免把研究结果写入生产输入。
    canonical = engine.parents[1] / "EngineDoc" / "07_Evidence"
    assert out.is_relative_to(canonical.resolve()), "--output must be under outer EngineDoc/07_Evidence"
    out.mkdir(parents=True, exist_ok=True)
    config = read(project / "ForestProject.json")
    artifact_root = project / config["assetDatabase"]["importedArtifactRoot"]
    scene = project / config["defaultScene"]
    reverse = collections.defaultdict(list)
    metas = []
    counts = collections.Counter()
    for path in sorted((project / config["assetDatabase"]["assetsRoot"]).rglob("*.meta")):
        meta = read(path)
        counts[meta["importer"]] += 1
        if meta["importer"] == "TextureImporter":
            metas.append((path, meta))
        elif meta["importer"] == "MaterialImporter":
            material = read(path.with_suffix(""))
            eligible = (material.get("materialType") == "pbr" and
                        not material.get("parameters", {}).get("alphaTest", False) and
                        all(not material.get(k) for k in ("shader", "shaderPasses", "customTextures")))
            # 仅材质 schema 的 textures 引用；不把任意字符串猜成资产依赖。
            textures = material.get("textures", {})
            entries = textures.items() if isinstance(textures, dict) else (
                (entry.get("slot", ""), entry.get("texture")) for entry in textures)
            for slot, ref in entries:
                if isinstance(ref, dict) and set(ref) == {"guid"} and ref["guid"]:
                    reverse[ref["guid"]].append(dict(material=material["guid"], slot=slot,
                        materialType=material["materialType"], alphaTest=material.get("parameters", {}).get("alphaTest", False),
                        materialPolicyEligible=eligible, path=path.with_suffix("").relative_to(project).as_posix()))
            for slot, ref in (material.get("customTextures") or {}).items():
                if isinstance(ref, dict) and set(ref) == {"guid"} and ref["guid"]:
                    reverse[ref["guid"]].append(dict(material=material["guid"], slot="custom:"+slot,
                        materialType=material["materialType"], alphaTest=material.get("parameters", {}).get("alphaTest", False),
                        materialPolicyEligible=False, path=path.with_suffix("").relative_to(project).as_posix()))
    rows, missing = [], []
    candidates = collections.defaultdict(list)
    for path, meta in metas:
        guid, settings = meta["guid"], meta.get("settings", {})
        cache = artifact_root / "Textures" / (guid + ".vtex")
        source = path.with_suffix("")
        if not cache.is_file():
            missing.append(dict(guid=guid, path=source.relative_to(project).as_posix(), settings=settings))
            continue
        d = artifact(cache)
        cap = settings.get("maxResidentDimension", 0)
        first = selected(d["mips"], cap)
        assert first < d["mipCount"], (path, cap)
        resident = sum(x[3] for x in d["mips"][first:])
        uses = reverse[guid]
        family = "GtaSnapshotR11" if "GtaSnapshotR11" in source.parts else "/".join(source.relative_to(project).parts[1:3])
        allowed_slots = {"basecolor", "normal", "metal", "metallic", "roughness", "ao"}
        policy_candidate = (bool(uses) and all(u["materialPolicyEligible"] and u["slot"].removesuffix("_texture") in allowed_slots for u in uses)
                            and settings.get("textureStreaming", "Auto") == "Auto" and settings.get("needMip", True)
                            and settings.get("precision", "low8") == "low8" and settings.get("textureType", "2d") == "2d")
        row = dict(guid=guid, path=source.relative_to(project).as_posix(), metaSHA256=sha(path),
            artifact=cache.relative_to(project).as_posix(), format=d["format"], sourceDimensions=[d["width"], d["height"]],
            residentDimensions=list(d["mips"][first][:2]), maxResidentDimension=cap, firstResidentMip=first,
            mipCount=d["mipCount"], completeMipChain=d["completeMipChain"],
            fullPayloadBytes=d["payloadBytes"], residentPayloadBytes=resident,
            existingCapOmittedPayloadBytes=d["payloadBytes"]-resident, inputKey=str(d["inputKey"]),
            family=family, settings=settings, materialUses=uses,
            materialPolicyCandidateOnly=policy_candidate,
            tail128PayloadBytes=sum(m[3] for m in d["mips"][max(first, selected(d["mips"], 128)):]),
            nextMipPayloadBytes=sum(m[3] for m in d["mips"][min(first+1, d["mipCount"]-1):]),
            sourceFileBytes=source.stat().st_size, artifactFileBytes=cache.stat().st_size)
        rows.append(row)
        # inputKey 含源内容指纹及 cook 设置，作为候选过滤；不独立证明相等。
        semantics = (d["inputKey"], d["format"], *row["residentDimensions"], cap,
                     settings.get("colorSpace", "sRGB"), settings.get("importChannel", 4),
                     settings.get("addressMode", "repeat"))
        candidates[semantics].append((row, d))
    duplicates = []
    for group in candidates.values():
        if len(group) < 2:
            continue
        verified = collections.defaultdict(list)
        for row, d in group:
            with (project / row["artifact"]).open("rb") as f:
                f.seek(d["dataOffset"] + d["mips"][row["firstResidentMip"]][2])
                h = hashlib.sha256(f.read(row["residentPayloadBytes"])).hexdigest()
            verified[h].append(row)
        for h, same in verified.items():
            if len(same) > 1:
                duplicates.append(dict(payloadSHA256=h, guids=[r["guid"] for r in same],
                    paths=[r["path"] for r in same], redundantInventoryPayloadBytes=sum(r["residentPayloadBytes"] for r in same[1:]),
                    scope="Inventory equality; concurrent GPU instances not measured"))
    sums = {k: sum(r[k] for r in rows) for k in ("residentPayloadBytes", "fullPayloadBytes", "tail128PayloadBytes",
            "nextMipPayloadBytes", "existingCapOmittedPayloadBytes", "sourceFileBytes", "artifactFileBytes")}
    summary = dict(date=datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).date().isoformat(), type="Read-only current texture inventory", status="COMPLETE_INVENTORY_NOT_RUNTIME_CLOSURE",
        scope="Project TextureImporter metadata and current vtex headers/tables; no claim of GPU residency, visibility or cook freshness",
        counts=dict(counts), cookedInventoryCount=len(rows), withoutVtexCount=len(missing), totals=sums,
        incompleteMipChainCount=sum(not r["completeMipChain"] for r in rows),
        cappedCount=sum(bool(r["firstResidentMip"]) for r in rows), byFormat=group_rows(rows,"format"),
        byFamily=group_rows(rows,"family"), byResidentMaxDimension=group_rows([dict(r, dim=max(r["residentDimensions"])) for r in rows],"dim"),
        byColorSpace=group_rows([dict(r, color=r["settings"].get("colorSpace","sRGB")) for r in rows],"color"),
        materialPolicyCandidates=dict(count=sum(r["materialPolicyCandidateOnly"] for r in rows),
            payloadBytes=sum(r["residentPayloadBytes"] for r in rows if r["materialPolicyCandidateOnly"]),
            tail128PayloadBytes=sum(r["tail128PayloadBytes"] for r in rows if r["materialPolicyCandidateOnly"]),
            caveat="Upper candidate set from all library materials; actual node/crowd/terrain/custom/pass uses may force residency"),
        duplicateGroups=len(duplicates), duplicateInventoryPayloadBytes=sum(g["redundantInventoryPayloadBytes"] for g in duplicates),
        duplicateCaveat="Only same-inputKey candidates verified by payload SHA256 with matching sampled semantics; not exhaustive pixel dedup",
        largest=sorted(rows,key=lambda r:r["residentPayloadBytes"],reverse=True)[:25])
    save(out/"texture_inventory.json", dict(summary=summary, rows=rows, withoutVtex=missing, duplicateGroups=duplicates))
    save(out/"texture_summary.json",summary)
    sources = [evidence/"CandidatePreviewBake07/profile/gpu_memory_snapshot.json",
               evidence/"CandidatePreviewBake07/profile/profile_capture.json", evidence/"CandidatePreviewBake07/stdout.log",
               evidence/"FormalPlay02/events/gi_event_report.json",evidence/"FormalPlay02/stdout.log",
               evidence/"MemoryAnalysis_20261202/vram_breakdown.json", evidence/"MemoryAnalysis_20261202/mesh_payloads.json",
               evidence/"MemoryAnalysis_20261202/source_mesh_payloads.json",evidence/"final_result.json",evidence/"status.json"]
    relevant = [p for p in (engine/"Source").rglob("*") if p.is_file() and p.suffix in (".h",".cpp") and
                any(s in p.name for s in ("Texture", "GIMemory", "GIProbe", "GIWorld", "SSGI", "AmbientSky", "SceneAssetDependency", "SceneProjectResource", "MemoryAllocator"))]
    required_names = {"VansRayTracing.cpp", "VansRayTracing.h", "VansRayTracingGIQueue.cpp", "VansScene.FramePreparation.cpp",
        "VansRenderSystem.cpp", "VansVKDevice.cpp", "VansVKResourceUpload.cpp", "VansSceneAssetRegistry.cpp",
        "VansVKRenderDataPreparation.cpp", "VansDerivedArtifactLayout.cpp", "VansAssetDatabase.cpp", "VansCamera.cpp"}
    relevant.extend(p for p in (engine/"Source").rglob("*") if p.is_file() and p.name in required_names)
    relevant.extend(p for folder in ("GI","GIProbeQueue","GIWorld","SSGI")
                    for p in (engine/"EngineAssets/Shaders"/folder).rglob("*") if p.is_file())
    relevant = sorted(set(relevant))
    assert required_names <= {p.name for p in relevant}
    git = lambda *args: subprocess.check_output(["git","-c",f"safe.directory={engine.as_posix()}","-C",str(engine),*args], text=True)
    baseline = dict(date=datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).date().isoformat(), timestamp=datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).isoformat(),
        scope="Current files rechecked; saved native run retained separately; no new native launch", engine=str(engine), project=str(project),
        gitHead=git("rev-parse","HEAD").strip(), gitStatus=git("status","--porcelain").splitlines(),
        scene=dict(path=str(scene),sha256=sha(scene)),editor=dict(path=str(a.editor),sha256=sha(a.editor)),
        configSHA256={p.relative_to(project).as_posix():sha(p) for p in [project/"ForestProject.json",project/"ProjectSettings/RenderSettings.json"]},
        sourceSHA256={p.relative_to(engine).as_posix():sha(p) for p in relevant},
        analyzerSHA256=sha(pathlib.Path(__file__).resolve()),
        evidenceSHA256={p.relative_to(evidence).as_posix():sha(p) for p in sources})
    save(out/"baseline.json",baseline)
    gi_formulas(evidence, scene, out)
    print(json.dumps({k:summary[k] for k in ("cookedInventoryCount","withoutVtexCount","totals","byFormat","materialPolicyCandidates","duplicateGroups","duplicateInventoryPayloadBytes","incompleteMipChainCount")},ensure_ascii=False,indent=2))


if __name__ == "__main__":
    main()
