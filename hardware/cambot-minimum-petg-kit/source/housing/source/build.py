# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Witness v7 M3 screw case with rear hinge and 10 mm rigid foot. Fit-test required."""
from pathlib import Path
import json,math
import cadquery as cq
from w_mount import box,knuckle2
from export_helpers import mesh,orient,write3mf
OUT=Path(__file__).resolve().parent.parent
P={}
pf=Path(__file__).with_name('parameters.json')
if pf.exists():P.update(json.loads(pf.read_text()))
P['pin_slot_length']=(P['header_count']-1)*P['header_pitch']+P['pin_size']+.8
P['pin_slot_center_y']=P['header_first_y']+(P['header_count']-1)*P['header_pitch']/2
for d in ['3mf','stl','step','previews']:(OUT/d).mkdir(exist_ok=True)
W,H,w=P['cavity_w'],P['cavity_h'],P['wall'];pcb=P['pcb_rear_z'];front=pcb+P['pcb_t'];fz=front+P['front_clear'];ft=P['face_t'];outer=W/2+w
case=box(W+2*w,H+2*w,P['floor'])
for side in [-1,1]:case=case.union(box(w,H+2*w,fz,side*(W/2+w/2)))
case=case.union(box(W,w,fz,0,H/2+w/2)).cut(box(P['antenna_w'],w+2,fz+2,0,H/2+w/2,2))
# No PCB underside posts: the existing pin channels locate the board.
# Open-top channels locate pin tips; current model assumes tips seated at floor.
# Closed channel ends register first/last pins; row count and end position are TBV.
for side in [-1,1]:
 x=side*P['header_rows']/2;rail=box(4.6,P['pin_slot_length']+2,P['pin_rail_top']-2,x,P['pin_slot_center_y'],2)
 slot=box(P['pin_slot_w'],P['pin_slot_length'],P['pin_rail_top'],x,P['pin_slot_center_y'],2)
 rail=rail.cut(slot)
 # Flared mouth makes vertical insertion easier without forcing the pins.
 mouth=cq.Workplane('XY').workplane(offset=P['pin_rail_top']-.6).rect(P['pin_slot_w'],P['pin_slot_length']).workplane(offset=.6).rect(P['pin_slot_w']+1.2,P['pin_slot_length']+1.2).loft().translate((x,P['pin_slot_center_y'],0))
 case=case.union(rail.cut(mouth))
 # Extend only the end walls, leaving both long channel sides unchanged.
 for end in [-1,1]:
  ey=P['pin_slot_center_y']+end*(P['pin_slot_length']/2+.5)
  case=case.union(box(4.6,1,P['pin_end_stop_top']-2,x,ey,2))
# USB end remains open; SD side access and ventilation retained.
case=case.cut(box(6,18,6.5,W/2+1,-8,3))
for side in [-1,1]:
 for y in [0,6,12]:case=case.cut(box(5,1.5,7,side*(W/2+1),y,5))
face=box(W+2*w,H+2*w,ft,z=fz)
# Wide-angle aperture using reported longitudinal lens position and 1 mm recess.
aperture=P['lens_od']+2*P['lens_recess']*math.tan(math.radians(P['fov_half']))+.6
face=face.cut(cq.Workplane('XY').circle(aperture/2).extrude(ft+2).translate((P['lens_x'],P['lens_y'],fz-1)))
face=face.cut(cq.Solid.makeCone(aperture/2,aperture/2+.6,.6,cq.Vector(P['lens_x'],P['lens_y'],fz+ft-.6)))
for x,y in P['led_xy']:face=face.cut(cq.Workplane('XY').circle(P['led_d']/2).extrude(ft+2).translate((x,y,fz-1)))
for x,y in P['button_xy']:face=face.cut(cq.Workplane('XY').circle(P['button_d']/2).extrude(ft+2).translate((x,y,fz-1)))
# External screw bosses preserve the existing internal PCB/header clearance.
for x,y in P['screw_xy']:
 boss=cq.Workplane('XY').circle(P['screw_boss_d']/2).extrude(fz).translate((x,y,0))
 case=case.union(boss)
 pilot=cq.Workplane('XY').circle(P['screw_pilot_d']/2).extrude(P['screw_pilot_depth']+.1).translate((x,y,fz-P['screw_pilot_depth']))
 case=case.cut(pilot).cut(cq.Solid.makeCone(P['screw_pilot_d']/2,P['screw_pilot_d']/2+.35,.35,cq.Vector(x,y,fz-.35)))
 face=face.union(cq.Workplane('XY').circle(P['screw_boss_d']/2).extrude(ft).translate((x,y,fz)))
 face=face.cut(cq.Workplane('XY').circle(P['screw_clearance_d']/2).extrude(ft+.2).translate((x,y,fz-.1)))
plain=face.clean()
# A broad tapered root joins each 4 mm square foot to the lid.
def foot(reach):
 x,y=P['foot_xy'];t=P['foot_w']
 stem=box(t,t,reach+.05,x,y,fz-reach)
 root=cq.Workplane('XY').workplane(offset=fz-1).rect(t,t).workplane(offset=1.05).rect(t+2,t+2).loft().translate((x,y,0))
 return stem.union(root)
solid=plain.union(foot(P['solid_foot_reach'])).clean()
lids={'cover_v7_solid_10mm':solid}
# Existing rear interface with root gussets.
k=knuckle2(P).rotate((0,0,0),(1,0,0),180)
for x in [-4.6,1.6]:
 for sign in [-1,1]:
  g=cq.Workplane('YZ').polyline([(sign*7,.5),(sign*10,.5),(sign*7.5,-3.5),(sign*7,-3.5)]).close().extrude(3).translate((x,P['pin_slot_center_y'],0));k=k.union(g)
case=case.union(k.translate((0,-13.5,.5))).clean()
def volume(s):return sum(v.Volume() for v in s.solids().vals())
board=box(P['pcb_w'],P['pcb_h'],P['pcb_t'],z=pcb)
chip=box(P['chip_w'],P['chip_h'],P['chip_height'],0,P['chip_center_y'],front)
lens=cq.Workplane('XY').circle(P['lens_od']/2).extrude(P['lens_tip_above_pcb']-P['chip_height']).translate((P['lens_x'],P['lens_y'],front+P['chip_height']))
pins=None;headers=None
for side in [-1,1]:
 for i in range(P['header_count']):
  pin=box(P['pin_size'],P['pin_size'],P['pin_projection'],side*P['header_rows']/2,P['header_first_y']+i*P['header_pitch'],pcb-P['pin_projection'])
  pins=pin if pins is None else pins.union(pin)
 h=box(P['header_plastic_w'],P['pin_slot_length'],P['header_plastic_height'],side*P['header_rows']/2,P['pin_slot_center_y'],pcb-P['header_plastic_height'])
 headers=h if headers is None else headers.union(h)
checks={'physical_fit_tested':False,'foot_contact_location_assumed':True,'modeled_lid_to_pcb_gap_mm':fz-front,'solid_foot_clearance_mm':fz-front-P['solid_foot_reach'],'case_outer_width_with_bosses_mm':48,'screw_pilot_nominal_mm':P['screw_pilot_d'],'pin_tip_floor_clearance_mm':pcb-P['pin_projection']-P['floor'],'retained_lens_aperture_mm':aperture,'pin_end_stop_header_clearance_mm':pcb-P['header_plastic_height']-P['pin_end_stop_top']}
for name,obj in [('board',board),('pins',pins),('header_plastic',headers)]:
 overlap=volume(case.intersect(obj));assert overlap<1e-5,(name,overlap);checks[name+'_case_overlap_mm3']=overlap
for name,lid in lids.items():
 checks[name]={}
 for label,obj in [('case',case),('chip',chip),('lens',lens)]:
  overlap=volume(lid.intersect(obj));assert overlap<1e-5,(name,label,overlap);checks[name][label+'_overlap_mm3']=overlap
 overlap=volume(lid.intersect(board));checks[name]['board_overlap_free_shape_mm3']=overlap
 if 'flex' not in name:assert overlap<1e-5,(name,'board',overlap)
 cq.exporters.export(cq.Compound.makeCompound([case.val(),lid.val()]),str(OUT/'step'/f'assembly_{name}.step'))
models={'case_v7_M3':orient(case,((0,1,0),90))}
models.update({name:orient(lid,((1,0,0),180)) for name,lid in lids.items()})
meshes={}
for name,shape in models.items():
 assert shape.val().isValid() and len(shape.solids().vals())==1,name
 m=mesh(shape);assert m.is_watertight and m.is_winding_consistent and len(m.split())==1,name
 meshes[name]=m;m.export(OUT/'stl'/f'{name}.stl');cq.exporters.export(shape,str(OUT/'step'/f'{name}.step'));write3mf(OUT/'3mf'/f'{name}.3mf',[(name,m,(90,90))])
 checks[name+'_mesh']={'valid_single_solid':True,'watertight':True}
for name in lids:write3mf(OUT/'3mf'/f'plate_case_and_{name}.3mf',[(n,meshes[n],(50+75*i,90)) for i,n in enumerate(['case_v7_M3',name])])

import trimesh
for name,lid in lids.items():
 scene=trimesh.Scene()
 for label,obj,col in [('Case',case,[70,145,170,255]),(name,lid,[225,160,65,255])]:
  m=mesh(obj);m.visual.face_colors=col;scene.add_geometry(m,node_name=label,geom_name=label)
 scene.export(str(OUT/f'assembly_{name}.glb'))
(OUT/'validation.json').write_text(json.dumps(checks,indent=2));pf.write_text(json.dumps(P,indent=2))
print(json.dumps(checks,indent=2))
