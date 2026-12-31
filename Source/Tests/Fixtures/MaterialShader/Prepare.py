"""在新目录生成独立的实际运行、Cook 或 Player 输入，不复制 Library。"""
from pathlib import Path
import argparse
import json
import shutil

ROOT = Path(__file__).resolve().parent


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def stamps(out, project):
    source = project / "Assets"
    dest = out / "Assets"
    for folder in ("Models/SurfaceInteraction", "Shaders/SurfaceInteraction"):
        shutil.copytree(source / folder, dest / folder)
    (dest / "Rendering").mkdir()
    for name in ("SurfaceInteraction.vrenderpass", "SurfaceStamp.mat"):
        for suffix in ("", ".meta"):
            shutil.copyfile(source / "Rendering" / (name + suffix), dest / "Rendering" / (name + suffix))
    required = {v["guid"] for v in read(dest / "Rendering/SurfaceStamp.mat")["textures"].values()}
    for folder in ("Textures/Footprints", "Textures/TireTracks"):
        for meta in (source / folder).rglob("*.meta"):
            guid = read(meta)["guid"]
            if guid in required:
                for path in (meta, meta.with_suffix("")):
                    target = dest / path.relative_to(source)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(path, target)
                required.remove(guid)
    if required:
        raise ValueError(f"Missing stamp textures {required}")
    render_pass = dest / "Rendering/SurfaceInteraction.vrenderpass"
    value = read(render_pass)
    for item in value["targets"]["color"]:
        item["size"].update(width=128, height=128)
    write(render_pass, value)
    settings = out / "ProjectSettings/RenderSettings.json"
    value = read(settings)
    value["projectRenderPasses"] = [{"guid": read(Path(str(render_pass) + ".meta"))["guid"]}]
    write(settings, value)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("scene", choices=("Wet", "NoCamera", "Stamp"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--draw", choices=("always", "once", "off"), default="once")
    parser.add_argument("--wetness", choices=("default", "0", "1"), default="1")
    parser.add_argument("--proxy", action="store_true", help="Static LOD, transmission and frame-slot binding test")
    parser.add_argument("--timeline", action="store_true", help="Two animated and one rigid shared renderer plus an independent GUID")
    parser.add_argument("--lighting", choices=("full", "ordinary"),
                        help="Wet scene with Skin, Cloth and Subsurface controls and no script")
    parser.add_argument("--coverage", choices=("solid", "cutout"),
                        help="Two shared quads, one mirrored, plus off-screen and visible submitted casters")
    parser.add_argument("--no-script", action="store_true")
    parser.add_argument("--stamp-project", type=Path)
    args = parser.parse_args()
    if args.scene == "Stamp" and not args.stamp_project:
        parser.error("Stamp requires --stamp-project with the AnimationV2Project root")
    if args.proxy:
        if args.scene != "Wet" or args.timeline or args.coverage or args.lighting:
            parser.error("--proxy uses Wet with its own renderer bindings")
        args.no_script = True
    if args.timeline:
        if args.scene != "Wet" or args.lighting:
            parser.error("--timeline uses Wet without a lighting override")
        args.no_script = True
    if args.lighting:
        if args.scene != "Wet":
            parser.error("--lighting uses the Wet scene")
        args.no_script = True
    if args.coverage:
        if args.scene != "Wet" or args.no_script:
            parser.error("--coverage requires the scripted Wet scene")
        args.draw = "always"
    out = args.output.resolve()
    if out.is_relative_to(ROOT):
        parser.error("Select a new directory outside the fixture")
    out.mkdir(parents=True)
    shutil.copytree(ROOT / "ProjectSettings", out / "ProjectSettings")
    (out / "Scenes").mkdir()
    (out / "Scripts").mkdir()
    project = read(ROOT / "ForestProject.json")
    scene = f"Scenes/{args.scene}.json"
    project.update(projectName=args.scene, defaultScene=scene)
    write(out / "ForestProject.json", project)
    data = read(ROOT / scene)
    if args.no_script:
        for entity in data["entities"]:
            entity["components"] = [c for c in entity["components"] if c["type"] != "Script"]
    if args.lighting:
        # 专用受光与普通受光都验证同一组正面。Wet 默认场景单独覆盖正反两面。
        for entity in data["entities"]:
            if entity["name"] in ("Red", "Green"):
                for component in entity["components"]:
                    if component["type"] == "Transform":
                        component["data"]["rotation"] = [0, 1, 0, 0]
    surfaces = ROOT.parents[3] / "EngineAssets/Shaders/Surfaces"
    if args.timeline or args.coverage:
        first = read(ROOT / "Assets/Materials/Green.mat")
        if args.timeline:
            rigid = next(e for e in data["entities"] if e["name"] == "Red Reverse")
            rigid["name"] = "Green Rigid"
            model = next(c for c in rigid["components"] if c["type"] == "ModelRenderer")
            model["data"]["materialOverrides"]["default"]["guid"] = first["guid"]
        else:
            data["entities"] = [e for e in data["entities"] if e["name"] != "Red Reverse"]
        second = next(e for e in data["entities"] if e["name"] == "Green Reverse")
        renderer = next(c for c in second["components"] if c["type"] == "ModelRenderer")
        renderer["data"]["materialOverrides"]["default"]["guid"] = first["guid"]
        if args.timeline:
            shutil.copyfile(ROOT / "Shared.vtimeline", out / "Shared.vtimeline")
        if args.coverage:
            transform = next(c for c in second["components"] if c["type"] == "Transform")
            transform["data"]["scale"][0] *= -1
            for entity in data["entities"]:
                for component in entity["components"]:
                    if component["type"] == "Script":
                        # 只有脚本引用这份 Skin，不创建任何持久节点。
                        guid = read(ROOT / "Assets/Materials/Emissive.mat")["guid"]
                        component["data"]["fields"]["skin"] = dict(guid=guid, assetType="material", domain="ProjectAsset")
                    if component["type"] in ("ModelRenderer", "PointLight"):
                        component["data"]["castShadows"] = True
    if args.proxy:
        for entity in data["entities"]:
            for component in entity["components"]:
                if component["type"] == "PointLight":
                    component["data"]["castShadows"] = True
                if component["type"] != "ModelRenderer":
                    continue
                renderer = component["data"]
                renderer["castShadows"] = True
                material = {"Red Reverse": "Emissive", "Green Reverse": "Green"}.get(entity["name"], "Lit")
                renderer["materialOverrides"]["default"]["guid"] = read(ROOT / f"Assets/Materials/{material}.mat")["guid"]
                if entity["name"] == "Green Reverse":
                    renderer["model"]["guid"] = read(ROOT / "Assets/Models/cube.obj.meta")["guid"]
    write(out / scene, data)
    script = "stamp_probe.lua" if args.scene == "Stamp" else "gpu_probe.lua"
    if not args.no_script:
        code = (ROOT / "Scripts" / script).read_text(encoding="utf-8")
        if script == "gpu_probe.lua":
            code = code.replace("self.repeatDraw or not self.started",
                                {"always": "true", "once": "not self.started", "off": "false"}[args.draw])
        if args.coverage:
            code = code.replace("self.coverageTest", "true" if args.coverage == "cutout" else "false")
        (out / "Scripts" / script).write_text(code, encoding="utf-8")
    for path in (ROOT / "Assets").rglob("*"):
        if not path.is_file():
            continue
        if args.scene != "Wet" and ("Materials" in path.parts or path.name.startswith(("CrossingQuad.", "Wet."))):
            continue
        if args.scene == "Stamp" and "Shaders" in path.parts:
            continue
        target = out / path.relative_to(ROOT)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)
    if args.scene == "Wet":
        green = out / "Assets/Materials/Green.mat"
        material = read(green)
        if args.wetness == "default":
            material["parameters"].pop("Wetness")
        else:
            material["parameters"]["Wetness"] = int(args.wetness)
        if args.coverage:
            skin = green.parent / "Emissive.mat"
            skin.rename(skin.with_name("Skin.mat"))
            skin.with_suffix(".mat.meta").rename(skin.with_name("Skin.mat.meta"))
            skin = green.parent / "Skin.mat"
            write(skin, dict(schemaVersion=2, guid=read(skin)["guid"],
                             shader={"guid": read(surfaces / "Skin.vshader.meta")["guid"]},
                             parameters={"scatterAmount": 0.65, "roughness": 0.62}))
            # 白色底图，中心 alpha 为零。同一份材质只改运行时裁剪字段。
            image = out / "Assets/Coverage.tga"
            header = bytearray(18)
            header[2], header[12], header[14], header[16], header[17] = 2, 16, 16, 32, 40
            pixels = b"".join(bytes((255, 255, 255, 0 if 4 <= x < 12 and 4 <= y < 12 else 255))
                              for y in range(16) for x in range(16))
            image.write_bytes(header + pixels)
            guid = "14208237-53e0-4351-b434-c6d504323626"
            write(image.with_suffix(".tga.meta"), dict(guid=guid, importer="TextureImporter", version=1,
                  settings=dict(usage="baseColorCutout", useCompress=False), subAssets={}))
            material["textures"] = {"BaseMap": {"guid": guid}}
        write(green, material)
        if args.proxy:
            glass = green.parent / "Emissive.mat"
            write(glass, dict(schemaVersion=2, guid=read(glass)["guid"],
                              shader={"guid": read(surfaces / "Glass.vshader.meta")["guid"]}))
        if args.lighting:
            for name, surface, values in [
                ("Red", "Skin", {"scatterAmount": 0.65, "roughness": 0.62}),
                ("Lit", "Cloth", {"sheenWeight": 0.8, "roughness": 0.55, "albedo": [0.07, 0.65, 0.56]}),
                ("Emissive", "Subsurface", {"subsurfaceAmount": 0.4, "thickness": 7})
            ]:
                path = green.parent / (name + ".mat")
                source = read(path)
                source["shader"] = {"guid": read(surfaces / (surface + ".vshader.meta"))["guid"]}
                source["parameters"] = values
                source.pop("textures", None)
                write(path, source)
            settings = out / "ProjectSettings/RenderSettings.json"
            config = read(settings)
            config.setdefault("startupResources", {})["lightingFeatures"] = {
                key: args.lighting == "full" for key in ("skin", "cloth", "subsurface")
            }
            write(settings, config)
    elif args.scene == "Stamp":
        stamps(out, args.stamp_project)


if __name__ == "__main__":
    main()
