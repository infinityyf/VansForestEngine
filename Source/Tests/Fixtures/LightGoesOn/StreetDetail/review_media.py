"""Extract unchanged native viewport frames and a bounded continuous crop."""
from pathlib import Path
import json,subprocess,argparse,re,math
from PIL import Image,ImageDraw,ImageFont
W=Path('D:/WorkSpace/ForestEngine')
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
F=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
ap=argparse.ArgumentParser();ap.add_argument('--run',default='Tour01');ap.add_argument('--output',default='Review');ap.add_argument('--video-name',default='street_detail_walkthrough.mp4');args=ap.parse_args()
R=E/args.run;O=E/args.output;O.mkdir(exist_ok=True)
captureWidth=json.loads((R/'run.json').read_text('utf-8')).get('captureWidth',1600);scale=captureWidth/1600
crop=[int(round(v*scale/2))*2 for v in (976,548,254,98)];cropFilter='crop='+':'.join(map(str,crop))
arrivals={m[0]:float(m[1])for m in re.findall(r'\[StreetDetailNative\] ARRIVED case=(?:tour|facility_views|patina|appearance|details) step=(\S+) t=([\d.]+)',(R/'stdout.log').read_text('utf-8',errors='replace'))}
names=[('workshop_bin','approved_workshop_bin'),('utility_chips','utility_spall_and_smear'),('access_wear','access_scuff_and_edge'),('drain_shoulder','drain_shoulder_chips'),('warehouse_patina','warehouse_exterior_patina'),('parking_spall','parking_edge_spall'),('warehouse_street_context','warehouse_wall_street_context'),('facilities_overview','facilities_street_overview'),('building_overview','finished_building_overview'),('station_front','bus_stop_front'),('stop_sign','stop_sign_along_street'),('bench_facing','correct_bench_facing'),('station_seating','station_seating'),('station_rear','station_back_context'),('telephone_front','telephone_front'),('telephone_header','telephone_header'),('phone_close','phone_front_close'),('cafe_door_clear','door_not_blocked'),('far_drain','far_drain_and_runoff'),('garden_chips','garden_damp_and_chipped_edge'),('west_closure','approved_west_closure'),('warehouse_outside','warehouse_entry_only')]
if json.loads((R/'run.json').read_text('utf-8')).get('routeCase') in ('appearance','details'):
 names=[(step,step)for step in arrivals if step.startswith(('appearance_','station_east_broadside_'))and any(t in step for t in ('wall','eave','window','side','wide','front','ground','native','controls'))]
views=[('opening',7.8)]+[(name,max(0,arrivals[step]-.7))for name,step in names if step in arrivals]
for step in ('original_station_east_face','waiting_end_ground_detail','original_station_west_face','original_phone_east_label','original_phone_back_label','original_phone_west_label','calibration_bottom_stain','station_front','station_east_face_native','station_east_face_original_flashlight','original_window_left_flashlight','original_window_right_flashlight'):
 if step in arrivals:views.append((step,max(0,arrivals[step]-.7)))
def ff(args):subprocess.run([str(F),'-v','error','-y']+args,check=True)
for name,t in views:
 ff(['-ss',str(t),'-i',str(R/'native_window.mp4'),'-vf',cropFilter,'-frames:v','1','-q:v','2',str(O/(name+'.jpg'))])
font=ImageFont.truetype('C:/Windows/Fonts/msyh.ttc',19)
sheet=Image.new('RGB',(480*4,302*math.ceil(len(views)/4)),(24,24,24));d=ImageDraw.Draw(sheet)
for i,(name,t) in enumerate(views):
 im=Image.open(O/(name+'.jpg'));im.thumbnail((480,270));x=i%4*480;y=i//4*302
 sheet.paste(im,(x,y));d.text((x+8,y+273),name,fill=(235,235,235),font=font)
sheet.save(O/'contact_sheet.jpg',quality=93)
ff(['-i',str(R/'native_window.mp4'),'-vf',cropFilter,'-c:v','libx264','-preset','veryfast','-crf','20','-pix_fmt','yuv420p','-movflags','+faststart',str(E/args.video_name)])
(O/'frames.json').write_text(json.dumps({'source':'../'+args.run+'/native_window.mp4','viewportCrop':crop,'colorExposureOrLightingEdits':False,'frames':[{'name':n,'seconds':t}for n,t in views]},indent=2)+'\n','utf-8')
