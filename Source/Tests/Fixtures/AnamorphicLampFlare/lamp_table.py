"""Exact light -> emitter -> material mapping from current production owners."""
from pathlib import Path
import json,re,sys
sys.dont_write_bytecode=True
from audit import P,E,save
s=json.loads((P/'Scenes/LightGoesOn.json').read_text('utf8'));by={x['name']:x for x in s['entities']};index={}
for p in (P/'Assets').rglob('*.meta'):
 try:index[json.loads(p.read_text('utf8'))['guid']]=p.with_suffix('')
 except (KeyError,ValueError):pass
text=(P/'Scripts/slice_lighting_profile.lua').read_text('utf8');group=text.split('["emitters"]=',1)[1]
mapping={key:re.findall('"([^"\\n]+)"',value) for key,value in re.findall(r'\["([^"\n]+)"\]=\{([^}]+)\}',group)}
for name in ('K01_LanternWest','K01_LanternEast'):mapping[name]=['K01_Bulb']
for name in ('West','Center','East'):mapping['Street342_'+name+'_Light']=['Street342_'+name+'_Lens']
mapping['WarehouseSequence_SwitchIndicator']=['WarehouseSequence_SwitchIndicatorLens']
warehouse={'Dusk_U01_SensorLight_Entry','Dusk_U01_SensorLight_NW','U01_G2_WorkLight','U01_NW_Bulkhead_UpperLobe288','U01_NW_Bulkhead_WallLobe293','StorageNorth_CeilingLight','StorageSouth_CeilingLight','WarehouseSequence_SwitchIndicator'}
rows=[]
for entity in s['entities']:
 light=next((c for c in entity['components'] if c['type'] in ('PointLight','SpotLight')),None)
 if not light:continue
 name=entity['name'];emit=[]
 for emitter in mapping.get(name,[]):
  e=by.get(emitter);r=next((c for c in e['components'] if c['type']=='ModelRenderer'),None) if e else None
  row=dict(name=emitter,entity=e and e['id'],found=bool(r),materials=[])
  if r:
   row['enabled']=r['enabled'];row['model']=str(index.get(r['data']['model']['guid']))
   for ref in r['data'].get('materialOverrides',{}).values():
    path=index.get(ref['guid']);d=json.loads(path.read_text('utf8')) if path else {};params=d.get('parameters',{})
    row['materials'].append(dict(guid=ref['guid'],path=str(path),emissive={k:v for k,v in params.items() if 'emiss' in k.lower()}))
  emit.append(row)
 owner='street_lighting.Lamp' if name.startswith('Street342_') else 'slice_lighting + warehouse_lighting' if name in warehouse else 'slice_lighting' if name in mapping else 'no visible emitter binding; flashlight or helper/disabled source'
 hdr='HDR not individually read back; static material emission plus native view only'
 if name=='Street342_Center_Light':hdr='Native SceneColor peak RGB [5.78125,6.6171875,7.609375] in P1_HDR_Street07; same-frame prefilter peak [4.71484375,5.39453125,6.203125]'
 rows.append(dict(light=name,guid=entity['id'],type=light['type'],authoredIntensity=light['data']['intensity'],color=light['data']['color'],owner=owner,emitters=emit,hdrMeasurement=hdr))
calibration=E/'lamp_hdr_calibration.json'
if calibration.exists():
 hdr={x['lamp']:x for x in json.loads(calibration.read_text('utf8'))['rows'] if not x.get('supersededBy')}
 for row in rows:
  key='Dusk_U01_SensorLight_NW' if row['light'] in ('U01_NW_Bulkhead_UpperLobe288','U01_NW_Bulkhead_WallLobe293') else row['light']
  if key in hdr:
   h=hdr[key];row['hdrMeasurement']=dict(run=h['run'],relativeLinearRGB=h['lampPeakPixelHDR'],relativeLuminance=h['lampPeakLuminance'],quantizationLower=h['lampPeakLowerRGB'],quantizationUpper=h['lampPeakUpperRGB'],state=h['state'],sharedEmitter=key!=row['light'])
  elif row['authoredIntensity']==0:row['hdrMeasurement']='Current authored source off; no independent emitting source contribution expected. This is a source-state classification, not a zero-valued background pixel measurement.'
save(E/'lamp_source_table.json',dict(date='2026-12-06',type='Exact source/emitter/owner audit with explicitly scoped HDR measurements',rows=rows))
print('lights',len(rows),'bound sources',sum(bool(x['emitters']) for x in rows),'missing bindings',[(x['light'],e['name']) for x in rows for e in x['emitters'] if not e['found']])
