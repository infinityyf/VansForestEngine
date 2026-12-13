local L=dofile('D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine/Source/Tests/Fixtures/LightGoesOn/StreetCurb/native_layout.lua')
L.accumulationRoute={
 {n='lens_walk_clear_original_car',x=12,z=1.45},{n='lens_step_down',x=14.5,z=3.35},{n='lens_position',x=12.0,z=3.45},
 {n='lens_ambient_curb_corner',look={15.75,-.025,2.39},fov=12,capture=true,captureDelay=4,hold=6},
 {n='lens_original_draw',press='H',wait=.3},{n='lens_original_wait_ready',waitPistolReady=true},
 {n='lens_original_light',press='L',wait=1.5,expectFlashlight=true},
 {n='lens_flashlight_curb_corner',look={15.75,-.025,2.39},fov=12,aim=true,capture=true,flashlightProof=true,captureDelay=4,hold=6},
 {n='lens_original_light_off',press='L',wait=.8},{n='lens_original_holster',press='H',wait=1.6},
 {n='lens_restored_ordinary_view',look={15.75,-.025,2.39},capture=true}}
return L
