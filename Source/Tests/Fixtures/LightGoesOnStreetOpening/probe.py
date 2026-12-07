"""Link only the standalone fixture to the existing official Release libraries."""
from pathlib import Path
import xml.etree.ElementTree as ET,subprocess as sp,os
F=Path(__file__).resolve().parent;W=Path.cwd();B=W/'ForestEngine/.build/cmake-win/ForestEngine'
out=W/'.scratch/WarehouseSequenceMedia'
g=next(e for e in ET.parse(B/'ForestContractTests.vcxproj').iter() if e.tag.endswith('ItemDefinitionGroup') and 'Release|' in e.get('Condition',''))
def options(k,prefix):
 values=next(e.text for e in g.iter() if e.tag.endswith('}'+k))
 return [prefix+'"'+v.replace('$(Configuration)','Release')+'"' for v in values.split(';') if v and not v.startswith(('%','CMAKE_INTDIR'))]
args=['/nologo','/MD','/EHsc','/utf-8','/std:c++17','/Fo"'+str(out/'probe.obj')+'"','/Fe"'+str(out/'probe.exe')+'"','/Tp"'+str(F/'button_probe.inl')+'"']+options('AdditionalIncludeDirectories','/I')+options('PreprocessorDefinitions','/D')+['/link','/incremental:no']+options('AdditionalLibraryDirectories','/LIBPATH:')+options('AdditionalDependencies','')
rsp=out/'probe.rsp';rsp.write_text(' '.join(args))
sp.run(['cl','@'+str(rsp)],cwd=B,check=True)
os.environ['PATH']=str(B/'Release')+os.pathsep+os.environ['PATH']
sp.run([out/'probe.exe',W/'LightGoesOnSliceDemoProject/Assets/UI/StartGame.xaml'],cwd=out,check=True)
