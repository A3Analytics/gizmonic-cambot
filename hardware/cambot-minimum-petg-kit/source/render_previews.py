# SPDX-License-Identifier: CERN-OHL-P-2.0
"""Render the released, mesh-based 3MF files into a GitHub image gallery.

Run from any directory. Uses numpy, trimesh and matplotlib from requirements.txt.
Display orientations are chosen for identification, not print placement.
"""
from pathlib import Path
import hashlib
import json
import zipfile
import xml.etree.ElementTree as ET
import numpy as np
import trimesh
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parent.parent
DIR = ROOT / '3mf'
NS = {'m': 'http://schemas.microsoft.com/3dmanufacturing/core/2015/02'}
PARTS = {
    'case_v7_M3': ('Camera case', 'M3 screw bosses · header-pin channels · rear mounting hinge', '#428a9b'),
    'cover_v7_solid_10mm': ('Solid hold-down cover', 'Camera and LED openings · 10 mm solid PCB hold-down', '#d08a32'),
    'dual_magnet_foot': ('Dual-magnet foot', 'Two external magnets mount underneath · removal lip', '#5479a8'),
    'rod_male_25': ('Male connector arm — 25 mm', 'Short shaft · solid spigot · two-finger end', '#429684'),
    'rod_male_50': ('Male connector arm — 50 mm', 'Long shaft · solid spigot · two-finger end', '#429684'),
    'rod_female_25_6-32': ('Female connector arm — 25 mm', 'Short shaft · receiving socket · 6-32 locking pilot', '#926da5'),
    'rod_female_50_6-32': ('Female connector arm — 50 mm', 'Long shaft · receiving socket · 6-32 locking pilot', '#926da5'),
}


def load_mesh(path):
    """Read released core-3MF meshes, applying their build transforms."""
    with zipfile.ZipFile(path) as archive:
        root = ET.fromstring(archive.read('3D/3dmodel.model'))
    assert root.get('unit') == 'millimeter', path
    objects = {}
    for obj in root.findall('m:resources/m:object', NS):
        element = obj.find('m:mesh', NS)
        if element is None:
            raise ValueError(f'{path}: component-based 3MF needs a component-aware reader')
        vertices = [[float(v.get(k)) for k in ('x','y','z')] for v in element.findall('m:vertices/m:vertex', NS)]
        faces = [[int(f.get(k)) for k in ('v1','v2','v3')] for f in element.findall('m:triangles/m:triangle', NS)]
        objects[obj.get('id')] = trimesh.Trimesh(vertices, faces, process=False)
    meshes = []
    for item in root.findall('m:build/m:item', NS):
        mesh = objects[item.get('objectid')].copy()
        if item.get('transform'):
            values = np.array(list(map(float, item.get('transform').split())))
            transform = np.eye(4)
            transform[:3, :3] = values[:9].reshape(3,3).T
            transform[:3, 3] = values[9:]
            mesh.apply_transform(transform)
        meshes.append(mesh)
    assert len(meshes) == 1, f'{path}: expected one released part'
    return meshes[0]


def raster_view(mesh, elevation, azimuth, color, size=700):
    """Orthographic triangle rasterizer with a depth buffer (no hidden-face bleed)."""
    el, az = np.radians([elevation, azimuth])
    direction = np.array([np.cos(el)*np.cos(az), np.cos(el)*np.sin(az), np.sin(el)])
    right = np.array([-np.sin(az), np.cos(az), 0.0])
    up = np.cross(direction, right)
    projected = mesh.vertices @ np.column_stack([right, up, direction])
    span = np.ptp(projected[:, :2], axis=0)
    scale = size * .83 / span.max()
    projected[:, :2] = (projected[:, :2] - projected[:, :2].mean(axis=0)) * scale
    # Center on silhouette bounds rather than triangle density.
    center = (projected[:, :2].min(axis=0)+projected[:, :2].max(axis=0))/2
    projected[:, :2] -= center
    projected[:, 0] += size/2
    projected[:, 1] = size/2-projected[:, 1]
    pixels = np.full((size,size,3), [247,249,251], dtype=np.uint8)
    depth = np.full((size,size), -np.inf)
    base = np.array(matplotlib.colors.to_rgb(color))*255
    light = direction*.8 + up*.5 - right*.3
    light /= np.linalg.norm(light)
    for face, normal in zip(mesh.faces, mesh.face_normals):
        if normal @ direction <= 0:
            continue
        v = projected[face]
        lo = np.maximum(np.floor(v[:,:2].min(axis=0)).astype(int),0)
        hi = np.minimum(np.ceil(v[:,:2].max(axis=0)).astype(int),size-1)
        if np.any(lo>hi): continue
        x,y = np.meshgrid(np.arange(lo[0],hi[0]+1)+.5,np.arange(lo[1],hi[1]+1)+.5)
        a,b,c = v
        denom = (b[1]-c[1])*(a[0]-c[0])+(c[0]-b[0])*(a[1]-c[1])
        if abs(denom)<1e-10: continue
        w0 = ((b[1]-c[1])*(x-c[0])+(c[0]-b[0])*(y-c[1]))/denom
        w1 = ((c[1]-a[1])*(x-c[0])+(a[0]-c[0])*(y-c[1]))/denom
        w2 = 1-w0-w1
        z = w0*a[2]+w1*b[2]+w2*c[2]
        target = depth[lo[1]:hi[1]+1,lo[0]:hi[0]+1]
        visible = (w0>=-1e-8)&(w1>=-1e-8)&(w2>=-1e-8)&(z>target)
        target[visible] = z[visible]
        rgb = np.clip(base*(.5+.5*max(0,normal@light)),0,255).astype(np.uint8)
        pixels[lo[1]:hi[1]+1,lo[0]:hi[0]+1][visible] = rgb
    return pixels


def render(stem, title, subtitle, color):
    path = DIR / f'{stem}.3mf'
    mesh = load_mesh(path)
    if stem == 'case_v7_M3':
        mesh.apply_transform(trimesh.transformations.rotation_matrix(-np.pi/2, [0,1,0]))
    mesh.apply_translation(-mesh.bounds.mean(axis=0))
    fig = plt.figure(figsize=(12,6), facecolor='#f7f9fb')
    fig.suptitle(title, fontsize=22, fontweight='bold', y=.97, color='#203343')
    fig.text(.5,.89,subtitle,ha='center',fontsize=12,color='#4b5d6a')
    # Reverse views expose both sides and the ends of sockets.
    views = [(27,-58,'View A'),(24,122,'View B')]
    if stem == 'case_v7_M3':
        views = [(35,-58,'Inside — PCB channels'),(-30,122,'Back — mounting hinge')]
    elif stem == 'cover_v7_solid_10mm':
        views = [(27,-58,'Inside — solid hold-down'),(-25,122,'Outside — camera opening')]
    for i,(elevation,azimuth,label) in enumerate(views,1):
        ax=fig.add_subplot(1,2,i)
        ax.imshow(raster_view(mesh,elevation,azimuth,color))
        ax.set_axis_off()
        ax.set_title(label,fontsize=11,color='#667782',y=.03)
    fig.text(.5,.045,f'{stem}.3mf',ha='center',fontsize=11,color='#203343',family='monospace')
    fig.text(.5,.012,'Display views only — use the 3MF and kit instructions for print orientation.',ha='center',fontsize=9,color='#667782')
    fig.subplots_adjust(left=0,right=1,bottom=.08,top=.87,wspace=-.05)
    fig.savefig(DIR/f'{stem}.png',dpi=125,facecolor=fig.get_facecolor())
    plt.close(fig)
    return {'file':path.name,'sha256':hashlib.sha256(path.read_bytes()).hexdigest(),'preview':f'{stem}.png'}


def main():
    assert {p.stem for p in DIR.glob('*.3mf')} == set(PARTS), 'Update gallery metadata for new or removed models'
    records=[render(stem,*meta) for stem,meta in PARTS.items()]
    (DIR/'preview-manifest.json').write_text(json.dumps(records,indent=2)+'\n')
    text=['# Printable parts — visual index','',
          'Click a rendering or filename to open its 3MF. These images are rendered from the files in this directory; they are identification views, not printing instructions. See the [kit build and assembly guide](../README.md) for orientation, supports, hardware and fit-testing.','',
          'The case has no landing strip. The cover uses a solid hold-down, not a spring. Arm lengths in the names describe shaft lengths, not overall part length.','']
    for stem,(title,subtitle,_) in PARTS.items():
        text += [f'## {title}','',f'[![{title}: {subtitle}]({stem}.png)]({stem}.3mf)','',f'[{stem}.3mf]({stem}.3mf) — {subtitle}.','']
    text += ['## Regenerate previews','','From the kit directory, with `source/requirements.txt` installed:','','```sh','python source/render_previews.py','```','',
             '`preview-manifest.json` records the source 3MF checksum for every image. Rendering does not modify printable geometry.','']
    (DIR/'README.md').write_text('\n'.join(text))
    print(f'Rendered {len(records)} models and updated visual index.')

if __name__ == '__main__':
    main()
