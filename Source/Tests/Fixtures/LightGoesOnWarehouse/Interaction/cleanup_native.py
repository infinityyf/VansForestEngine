"""Remove only unchanged, self-owned generated native fixture files after close.

Never removes production candidates/assets, Library, runtime, another package or
any evidence. Requires the same stage3 lease and no native rendering process.
"""
from pathlib import Path
import argparse, sys
sys.dont_write_bytecode=True
from prepare_native import check_lease, json_bytes, load, sha
from run_native import process_inventory


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--project',type=Path,required=True);parser.add_argument('--output',type=Path,required=True);parser.add_argument('--remove-generated',action='store_true');a=parser.parse_args()
    project=a.project.resolve();manifest=load(project/'SourceAssets/WarehouseInteraction_20261205/native_generated_manifest.json')
    allowed={'Scenes/WarehouseInteraction_Stage3_Test.json','Scripts/_WarehouseInteractionStage3.lua',
             'Assets/Cinematics/WarehouseInteractionStage3/Wide.vtimeline','Assets/Cinematics/WarehouseInteractionStage3/Wide.vtimeline.meta',
             'Assets/Cinematics/WarehouseInteractionStage3/Close.vtimeline','Assets/Cinematics/WarehouseInteractionStage3/Close.vtimeline.meta'}
    paths=[]
    for row in manifest['outputs']:
        assert row['path']in allowed,'Unexpected generated namespace'
        p=(project/row['path']).resolve();assert p.is_relative_to(project),'Generated path escaped project'
        assert p.exists()and sha(p.read_bytes())==row['sha256'],'Not an unchanged own generated file'
        paths.append(p)
    result={'date':'2026-12-05','type':'Scoped native fixture cleanup','removed':False,'files':[str(p)for p in paths],'bytes':sum(p.stat().st_size for p in paths)}
    if a.remove_generated:
        check_lease(project);assert not process_inventory(),'Close native sessions before removing fixture files'
        assert load(project/'ForestProject.json')['defaultScene']!='Scenes/WarehouseInteraction_Stage3_Test.json','Restore original project default first'
        for p in paths:p.unlink()
        result['removed']=True
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_bytes(json_bytes(result));print(result)


if __name__=='__main__':main()
