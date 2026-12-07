"""在独立 SplineIKTestProject 增加 U01 纤维效果台，不写实际关卡。"""
import argparse
import copy
import json
import math
import shutil
from pathlib import Path
from MakeTestProject import guid, write, metadata, entity, component, renderer, goal


def read(path): return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--project",required=True)
    args=parser.parse_args()
    project=Path(args.project).resolve()
    source, out=project/"Assets/Fiber",project/"Assets/GameFiber"
    base_scene=read(project/"Scenes/SplineIK.json")
    config=read(project/"ForestProject.json")
    model_settings=read(source/"SK_Fiber_A.fbx.meta")["settings"]
    material=read(source/"Floor.mat")
    materials={}
    for name,color,roughness in [("WetAsh",[.64,.67,.61],.24),("Cut",[.19,.018,.012],.19),
                                 ("Steel",[.12,.15,.16],.72),("ArmProxy",[.42,.27,.16],.8)]:
        value=copy.deepcopy(material);value.update(guid=guid(name),textures={})
        value["parameters"].update(albedo=color,roughness=roughness)
        write(out/(name+".mat"),value);metadata(out/(name+".mat"),"MaterialImporter",value["guid"])
        materials[name]=value["guid"]
    models=["SK_GameFiber","SK_GameFiber_Root","SK_GameFiber_Distal","SM_ForearmProxy"]
    for name in models: metadata(out/(name+".fbx"),"ModelImporter",guid(name),model_settings)
    definitions={}
    for name in models[:3]:
        rig=read(source/"Fiber_A.vanimrig");rig.update(name=name+" Rig",skeletonGuid=guid(name))
        rig["splineChains"][0]["rootUpAxisLocal"]=[1,0,0]
        write(out/(name+".vanimrig"),rig);metadata(out/(name+".vanimrig"),"AnimationRigImporter",guid(name+"/rig"))
        animator=read(source/"Fiber_A.vanimator");animator.update(name=name+" Controller",animationRigGuid=guid(name+"/rig"))
        clip_meta=out/(name+"_Scene.vclip.meta")
        if clip_meta.exists():
            animator["clips"]=[{"name":"Neutral","asset":{"guid":read(clip_meta)["guid"],
                "pathHint":"Assets/GameFiber/"+name+"_Scene.vclip"}}]
        animator["editor"]={"previewModel":{"guid":guid(name),"pathHint":"Assets/GameFiber/"+name+".fbx"}}
        animator["parameters"]=[{"name":"FiberWeight","type":"float","default":1},{"name":"FiberTwist","type":"float","default":0}]
        for i in range(1,13):
            p=[0,0,.12] if i==1 else [(i-1)/10*2.9,0,.1]
            animator["parameters"].append({"name":"Path"+str(i),"type":"vector3","default":p})
        props=animator["graphs"][1]["graph"]["nodes"][1]["properties"]
        props["controlPoints"]=[goal("Path"+str(i)) for i in range(1,13)]
        write(out/(name+".vanimator"),animator);metadata(out/(name+".vanimator"),"AnimatorControllerImporter",guid(name+"/animator"))
        definitions[name]={"animator":guid(name+"/animator"),"rig":guid(name+"/rig")}
    entities=[];actors=[]
    rotation=[-math.sqrt(.5),0,0,math.sqrt(.5)]
    for label,model,entry,position in [
        ("MainFiber","SK_GameFiber","MainFiber",[-1,.02,0]),
        ("RootPiece","SK_GameFiber_Root","RootPiece",[-1,.02,0]),
        ("DistalPiece","SK_GameFiber_Distal","DistalPiece",[-1,.02,0]),
        ("SupportLeft","SK_GameFiber","SupportLeft",[-.85,.02,-.26]),
        ("SupportRight","SK_GameFiber","SupportRight",[-.85,.02,.26])]:
        render=renderer(guid(model),materials["WetAsh"],multi=True)
        render["submeshMaterialOverrides"]["1"]={"guid":materials["Cut"]}
        animation={"mesh_group":model,"animator":{"guid":definitions[model]["animator"]},
                   "rig":{"guid":definitions[model]["rig"]},"root_motion":False,
                   "extract_graph_root_motion":False,"normalize_root_pose":False,"targetBindings":[]}
        components=[component(label,"ModelRenderer",render),component(label,"Animation",animation),
                    component(label,"Script",{"path":"Scripts/game_fiber.lua","entry":entry,"language":"lua","fields":{}})]
        if "Piece" in label: components[0]["enabled"]=False
        entities.append(entity(label,position,components,rotation=rotation))
        actors.append({"name":label,"guid":guid(label),"animation":guid(label+"/Animation"),"script":guid(label+"/Script")})
    cube=config["runtimeAssetBindings"]["cube"]
    def box(name,pos,scale,mat="Steel"):
        entities.append(entity(name,pos,[component(name,"ModelRenderer",renderer(cube,materials[mat]))],scale))
    box("WetConcrete",[0,-.13,0],[4,.1,3])
    box("G2_SupplyBox",[-1.15,.28,.2],[.25,.28,.38])
    # 两侧支架只提供空间尺度和压迫感，不制作完整仓库或角色。
    for side in [-1,1]:
        for x in [-1.6,2]: box("RackPost"+str(side)+str(x),[x,1.1,side*.95],[.045,1.1,.045])
        for y in [.4,1.4,2.1]: box("Shelf"+str(side)+str(y),[.2,y,side*1.15],[1.85,.035,.35])
    entities.append(entity("ForearmScaleProxy",[-.2,.97,0],[component("ForearmScaleProxy","ModelRenderer",renderer(guid("SM_ForearmProxy"),materials["ArmProxy"],multi=True))],rotation=rotation))
    entities += [copy.deepcopy(e) for e in base_scene["entities"] if e["name"] in ("Sun","MainCamera")]
    for e in entities:
        if e["name"]=="MainCamera":
            transform=e["components"][0]["data"]
            transform["position"]=[-4.2,1.8,.15]
            pitch,yaw=math.atan2(-.7,math.hypot(4.2,.15)),math.atan2(-.15,4.2)
            transform["rotation"]=[math.sin(pitch/2)*math.cos(yaw/2),math.cos(pitch/2)*math.sin(yaw/2),
                                   -math.sin(pitch/2)*math.sin(yaw/2),math.cos(pitch/2)*math.cos(yaw/2)]
    write(project/"Scenes/U01_FiberEffects.json",{"schemaVersion":2,"sceneGuid":guid("U01-FiberEffects"),
          "entities":entities,"settings":base_scene["settings"]})
    config["defaultScene"]="Scenes/U01_FiberEffects.json"
    write(project/"ForestProject.json",config)
    write(project/"game_fiber_manifest.json",{"date":"2026-12-02","scene":"Scenes/U01_FiberEffects.json",
        "actors":actors,"durationSeconds":32,"physical":False,"arm":"standard scale cylinder, not Daniel character",
        "phases":["dormant","rise","approach","wrap","root_sever","reconnect","body_recoil","invert","residue_alive","main_stopped"]})
    shutil.copyfile(Path(__file__).with_name("game_fiber.lua"),project/"Scripts/game_fiber.lua")
    print("GAME_FIBER_PROJECT_PASS",len(entities),"entities; 5 animation instances, 3 visible intact / 4 at sever")


if __name__=="__main__": main()
