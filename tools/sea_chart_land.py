"""Offline continental fill in the physical atlas frame; no runtime meshing."""
from collections import defaultdict
import math
from pathlib import Path
import struct
import subprocess

from patch_metal_portobello_ground import HEADER, MATERIAL, OBJECT, parse_gm, _name
from prepare_puerto_rico_city import clip, vertices, metadata
from prepare_seamless_sea_assets import OUTPUT, labels, sha, source

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT/'experiments/native-metal/engine/src/libs/geometry/third_party/clipper2'
UNITS = 32768
# Full playable 3D sea continental domain in atlas map units (1 unit = 50 m).
# Encloses 100% of Yucatan, Bay of Campeche, western/northern Gulf of Mexico (to Z=+669.18),
# Central America/Panama, and South America/Orinoco/Guyana (to X=+1118.76) past the ±1024 map walls.
SEA_CLOSURE_BOUNDS = (-1130.0, -1130.0, 1130.0, 680.0)


def polygons(mode, paths, clips=None):
    """Clipper2 uses an integer grid finer than the native chart float grid."""
    if not paths or (clips is not None and not clips and mode in ('intersection', 'clip-mesh')):
        return []
    if mode == 'difference' and clips is not None and not clips:
        return list(paths)
    cpp = ROOT/'tools/seamless_sea_chart.cpp'
    sources = [cpp, VENDOR/'src/clipper.engine.cpp', VENDOR/'src/clipper.triangulation.cpp']
    headers = sorted((VENDOR/'include/clipper2').glob('*.h'))
    compiler = subprocess.check_output(['/usr/bin/c++', '--version']).splitlines()[0]
    key = sha(b''.join(p.read_bytes() for p in sources+headers)+compiler+b'-std=c++17 -O2')
    directory = OUTPUT/'chart'
    directory.mkdir(parents=True, exist_ok=True)
    executable = directory/('polygons-'+key[:16])
    if not executable.is_file():
        subprocess.run(['/usr/bin/c++', '-std=c++17', '-O2', '-I'+str(VENDOR/'include'),
                        *map(str,sources), '-o', str(executable)], check=True, timeout=120)
    content = struct.pack('<I',len(paths))
    for path in paths:
        content += struct.pack('<I',len(path))+b''.join(struct.pack('<2q',*p) for p in path)
    if clips is not None:
        content+=struct.pack('<I',len(clips))
        for path in clips:
            content+=struct.pack('<I',len(path))+b''.join(struct.pack('<2q',*p) for p in path)
    identity = sha(mode.encode()+content+key.encode())
    src_path, target = directory/(identity+'.input'), directory/(identity+'.polygons')
    if not target.is_file():
        src_path.write_bytes(content)
        subprocess.run([str(executable), mode, str(src_path), str(target)], check=True, timeout=120)
    raw = target.read_bytes()
    count, = struct.unpack_from('<I',raw);offset=4
    result=[]
    for _ in range(count):
        size, = struct.unpack_from('<I',raw,offset);offset+=4
        result.append([struct.unpack_from('<2q',raw,offset+i*16) for i in range(size)])
        offset+=size*16
    if offset!=len(raw):
        raise ValueError('Trailing chart polygon data')
    return result


def signed_area(path):
    return sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(path,path[1:]+path[:1]))/2


def arc(path, start, finish):
    return (path[start:]+path[:start])[:(finish-start)%len(path)+1]


def weights(p, triangle):
    a,b,c=triangle
    cross=lambda a,b:a[0]*b[1]-a[1]*b[0]
    edge=lambda a,b:(b[0]-a[0],b[2]-a[2])
    denominator=cross(edge(a,b),edge(a,c))
    if abs(denominator)<1e-9:return None
    q=(p[0]-a[0],p[1]-a[2])
    b_=cross(q,edge(a,c))/denominator
    c_=cross(edge(a,b),q)/denominator
    return 1-b_-c_,b_,c_


def interpolate(p, triangle):
    w=weights(p,triangle)
    if w is None:raise ValueError('Vertical mainland texture projection')
    result=[sum(w[i]*triangle[i][k] for i in range(3)) for k in range(len(triangle[0]))]
    result[0],result[2]=p
    if len(result)>6:
        result[6]=sum(max(0,min(255,round(sum(w[i]*((triangle[i][6]>>s)&255) for i in range(3)))))<<s
                      for s in (0,8,16,24))
    return result


def closest_point(p, triangle):
    w=weights(p,triangle)
    if w is not None and min(w)>=0:return p
    candidates=[]
    for a,b in zip(triangle,triangle[1:]+triangle[:1]):
        dx,dz=b[0]-a[0],b[2]-a[2];length=dx*dx+dz*dz
        t=max(0,min(1,((p[0]-a[0])*dx+(p[1]-a[2])*dz)/length)) if length else 0.
        candidates.append((a[0]+t*dx,a[2]+t*dz))
    return min(candidates,key=lambda q:math.dist(p,q))


def _catmull_rom(waypoints_map, samples_per_segment=10):
    """Smooth C1 coastline bridge through map-space waypoints (endpoints exact)."""
    n=len(waypoints_map)
    if n<2:
        return [(round(x*UNITS),round(z*UNITS)) for x,z in waypoints_map]
    pts=[waypoints_map[0]]+list(waypoints_map)+[waypoints_map[-1]]
    out=[]
    for i in range(1,len(pts)-2):
        p0,p1,p2,p3=pts[i-1],pts[i],pts[i+1],pts[i+2]
        steps=max(2,samples_per_segment)
        for s in range(steps):
            if i>1 and s==0:
                continue
            t=s/steps;t2=t*t;t3=t2*t
            x=.5*((2.*p1[0])+(-p0[0]+p2[0])*t+(2.*p0[0]-5.*p1[0]+4.*p2[0]-p3[0])*t2+(-p0[0]+3.*p1[0]-3.*p2[0]+p3[0])*t3)
            z=.5*((2.*p1[1])+(-p0[1]+p2[1])*t+(2.*p0[1]-5.*p1[1]+4.*p2[1]-p3[1])*t2+(-p0[1]+3.*p1[1]-3.*p2[1]+p3[1])*t3)
            pt=(round(x*UNITS),round(z*UNITS))
            if not out or out[-1]!=pt:
                out.append(pt)
    end_pt=(round(waypoints_map[-1][0]*UNITS),round(waypoints_map[-1][1]*UNITS))
    if not out or out[-1]!=end_pt:
        out.append(end_pt)
    return out


def _back_apron_disks(back, end_margin_map=14.0, radius_map=22.0, spacing_map=7.0, sides=12):
    """Build smooth inland coastal apron disks along back so Pacific/Campeche ridges slope to y=0."""
    if len(back)<2:
        return []
    cum=[0.]
    for a,b in zip(back,back[1:]):
        cum.append(cum[-1]+math.hypot(b[0]-a[0],b[1]-a[1])/UNITS)
    total=cum[-1]
    if total<=2.*end_margin_map:
        return []
    centers=[]
    last_s=-1e9
    for i in range(len(back)-1):
        s0,s1=cum[i],cum[i+1]
        if s1<end_margin_map or s0>total-end_margin_map:
            continue
        seg=max(1e-6,s1-s0)
        steps=max(1,math.ceil(seg/spacing_map))
        for k in range(steps+1):
            t=k/steps
            s=s0+t*seg
            if s<end_margin_map or s>total-end_margin_map or s-last_s<spacing_map*.45:
                continue
            cx=(back[i][0]*(1.-t)+back[i+1][0]*t)/UNITS
            cz=(back[i][1]*(1.-t)+back[i+1][1]*t)/UNITS
            centers.append((cx,cz))
            last_s=s
    unit_circle=[(math.cos(2.*math.pi*j/sides),math.sin(2.*math.pi*j/sides)) for j in range(sides)]
    disks=[]
    for cx,cz in centers:
        disk=[(round((cx+radius_map*ux)*UNITS),round((cz+radius_map*uz)*UNITS)) for ux,uz in unit_circle]
        if signed_area(disk)<0:
            disk.reverse()
        disks.append(disk)
    return disks


def _collect_surface(triangles_map):
    """Build union footprint, waterline vertex set, and exact spatial height sampler."""
    paths=[];water=set();heights={};native_tris=[];native_buckets={};n_step=4.
    for poly in triangles_map:
        points=[(round(p[0]*UNITS),round(p[2]*UNITS)) for p in poly]
        if len(points)<3:
            continue
        area=sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(points,points[1:]+points[:1]))
        if not area:
            continue
        if area<0:
            points.reverse()
        paths.append(points)
        for p in poly:
            key=(round(p[0]*UNITS),round(p[2]*UNITS))
            heights[key]=max(heights.get(key,-math.inf),p[1])
            if abs(p[1])<1e-5:
                water.add(key)
        for i in range(1,len(poly)-1):
            tri=(poly[0],poly[i],poly[i+1])
            if abs((tri[1][0]-tri[0][0])*(tri[2][2]-tri[0][2])-(tri[1][2]-tri[0][2])*(tri[2][0]-tri[0][0]))<1e-8:
                continue
            idx=len(native_tris);native_tris.append(tri)
            for bx in range(math.floor(min(v[0] for v in tri)/n_step),math.floor(max(v[0] for v in tri)/n_step)+1):
                for bz in range(math.floor(min(v[2] for v in tri)/n_step),math.floor(max(v[2] for v in tri)/n_step)+1):
                    native_buckets.setdefault((bx,bz),[]).append(idx)

    def sample_native_height(key):
        if key in heights:
            return max(0.,heights[key])
        px,pz=key[0]/UNITS,key[1]/UNITS
        bx0,bz0=math.floor(px/n_step),math.floor(pz/n_step)
        best_h=None;best_d2=0.25*0.25
        for dx in (-1,0,1):
            for dz in (-1,0,1):
                for idx in native_buckets.get((bx0+dx,bz0+dz),()):
                    tri=native_tris[idx]
                    q=closest_point((px,pz),tri)
                    d2=(px-q[0])**2+(pz-q[1])**2
                    if d2<=1e-6:
                        h=max(0.,interpolate(q,tri)[1])
                        best_h=h if best_h is None or best_d2>1e-6 else max(best_h,h)
                        best_d2=0.
                    elif best_d2>1e-6 and d2<best_d2:
                        best_d2=d2
                        best_h=max(0.,interpolate(q,tri)[1])
        val=0. if best_h is None else best_h
        heights[key]=val
        return val

    union_polys=polygons('union',paths)
    return union_polys,water,heights,sample_native_height


def mainland_surface(files, prepared, *, exclude_generated=True):
    """Use projected native render triangles, retaining waterline provenance."""
    tree=prepared['model_trees']['Mainland']['terrain']
    tx,tz=prepared['atlas_frames']['bodies']['Mainland']['body_to_atlas'][4:]
    tx/=50.;tz/=50.
    polys=[]

    def visit(entry):
        if exclude_generated and entry.get('label')=='terrain_inland':
            return
        data=files['RESOURCE/MODELS/SeamlessSeaChart/'+Path(entry['path']).name]
        g=parse_gm(data)
        for obj in g['objects']:
            if not obj[2]&1:
                continue
            for triangle in vertices(g,obj):
                poly=clip(list(triangle),1,0.,True)
                if len(poly)>=3:
                    polys.append([(p[0]+tx,p[1],p[2]+tz,*p[3:]) for p in poly])
        for child in entry.get('children',[]):
            visit(child)
    visit(tree)
    union_polys,water,heights,sampler=_collect_surface(polys)
    for poly in union_polys:
        for pt in poly:
            sampler(pt)
    return union_polys,water,heights


def _sea_models_surface(sea_models, body_to_atlas):
    """Collect authored 3D sea Mainland triangles directly in map units."""
    tx,tz=body_to_atlas[4]/50.,body_to_atlas[5]/50.
    scale=1./50.
    polys=[]
    for data,local_to_body in sea_models:
        a,b,c,d,lx,lz=local_to_body
        g=parse_gm(data)
        for obj in g['objects']:
            if not obj[2]&1:
                continue
            for triangle in vertices(g,obj):
                transformed=[]
                for v in triangle:
                    bx=a*v[0]+b*v[2]+lx
                    bz=c*v[0]+d*v[2]+lz
                    transformed.append((bx*scale+tx,v[1]*scale,bz*scale+tz,*v[3:]))
                poly=clip(transformed,1,0.,True)
                if len(poly)>=3:
                    polys.append(poly)
    union_polys,water,heights,sampler=_collect_surface(polys)
    for poly in union_polys:
        for pt in poly:
            sampler(pt)
    return union_polys,water,heights


def _coastal_relief_noise(x_map, z_map):
    """Deterministic multi-octave C1 terrain relief in map units (1 unit = 50 m)."""
    n1 = math.sin(x_map * 0.083 + z_map * 0.061) * math.cos(x_map * 0.047 - z_map * 0.079)
    n2 = math.sin(x_map * 0.211 - z_map * 0.173 + 1.3) * math.cos(x_map * 0.157 + z_map * 0.229 - 0.7)
    n3 = math.sin(x_map * 0.530 + z_map * 0.470 + 2.4) * math.sin(x_map * 0.410 - z_map * 0.590 + 0.9)
    return 0.58 * n1 + 0.29 * n2 + 0.13 * n3


def inland_boundary(stock, native, water=None):
    """Replace the stock mainland's Caribbean arc with native backland and smooth eastern joins.

    Departs the native eastern beach right east of Boca de la Sierpe (skipping stock mein.gm's
    obsolete unshifted Paraguana and Araya peninsula cones) while keeping Yucatan/Mexico/lakes
    intact and strictly eliminating any detached seaward fragments on the Caribbean side.
    """
    coast=list(max(native,key=lambda p:abs(signed_area(p))))
    if signed_area(coast)<0:
        coast.reverse()
    north=max(range(len(coast)),key=lambda i:coast[i][1])
    east_extremum=max(range(len(coast)),key=lambda i:coast[i][0])
    east_join=east_extremum
    if water:
        cape_candidates=[i for i,p in enumerate(coast)
                         if p in water and p[0]>round(205.*UNITS) and round(-963.*UNITS)<=p[1]<=round(-955.*UNITS)]
        if cape_candidates:
            east_join=max(cape_candidates,key=lambda i:(coast[i][1],coast[i][0]))
    idx_arc_a=set(arc(list(range(len(coast))),north,east_join))
    if east_extremum in idx_arc_a:
        back=arc(coast,north,east_join)
    else:
        back=list(reversed(arc(coast,east_join,north)))

    original=list(max(stock,key=lambda p:abs(signed_area(p))))
    if signed_area(original)<0:
        original.reverse()
    a=min(range(len(original)),key=lambda i:math.dist(back[0],original[i]))
    # Join east of stock mein.gm's obsolete Paraguana cone (X=180..425, Z=-827.35).
    b1_target=(round(462.82*UNITS),round(-922.37*UNITS))
    b1=min(range(len(original)),key=lambda i:math.dist(b1_target,original[i]))
    candidates=[arc(original,b1,a),list(reversed(arc(original,a,b1)))]
    retained=list(min(candidates,key=lambda p:min(v[0] for v in p)))

    # Smoothly bypass stock mein.gm's duplicate Araya spike (X=676..810, Z=-832) along Gulf of Paria.
    c1_target=(round(676.61*UNITS),round(-910.50*UNITS))
    c2_target=(round(809.72*UNITS),round(-913.50*UNITS))
    c1=min(range(len(retained)),key=lambda i:math.dist(c1_target,retained[i]))
    c2=min(range(len(retained)),key=lambda i:math.dist(c2_target,retained[i]))
    if 0<=c1<c2<len(retained) and c2-c1<450:
        p_c1=(retained[c1][0]/UNITS,retained[c1][1]/UNITS)
        p_c2=(retained[c2][0]/UNITS,retained[c2][1]/UNITS)
        araya_bridge=_catmull_rom([p_c1,(710.0,-918.0),(748.0,-925.0),(782.0,-919.0),p_c2],10)
        retained=retained[:c1]+araya_bridge+retained[c2+1:]

    p_east=(back[-1][0]/UNITS,back[-1][1]/UNITS)
    p_b1=(retained[0][0]/UNITS,retained[0][1]/UNITS)
    east_bridge=_catmull_rom([p_east,(228.0,-961.5),(265.0,-954.0),(315.0,-942.0),(375.0,-933.0),(425.0,-927.5),p_b1],12)

    boundary=back+east_bridge[1:-1]+retained
    if signed_area(boundary)<0:
        boundary.reverse()
    outer_union=polygons('union',[boundary])
    holes=[p for p in stock if signed_area(p)<0]
    with_holes=polygons('union',[*outer_union,*holes]) if holes else outer_union
    native_outer=[p for p in native if signed_area(p)>0]
    raw_result=polygons('difference',with_holes,native_outer)

    # Keep only the primary continental body, legitimate inland lakes (holes), and
    # Lake Texcoco's inland island (-966, -294); drop any detached coastal/harbor slivers.
    outers=[p for p in raw_result if signed_area(p)>0]
    inners=[p for p in raw_result if signed_area(p)<0]
    if not outers:
        raise ValueError('Empty continental fill boundary')
    primary_continent=max(outers,key=signed_area)
    p_xmin=min(v[0] for v in primary_continent)
    p_xmax=max(v[0] for v in primary_continent)
    p_zmin=min(v[1] for v in primary_continent)
    p_zmax=max(v[1] for v in primary_continent)
    kept_outers=[primary_continent]
    for p in outers:
        if p is primary_continent:
            continue
        area_map=signed_area(p)/(UNITS*UNITS)
        cx=sum(v[0] for v in p)/(len(p)*UNITS)
        cz=sum(v[1] for v in p)/(len(p)*UNITS)
        if -1020.0<=cx<=-910.0 and -360.0<=cz<=-240.0 and area_map>=15.0:
            kept_outers.append(p)
        elif area_map>=25000.0:
            kept_outers.append(p)
    kept_inners=[h for h in inners
                 if min(v[0] for v in h)>p_xmin and max(v[0] for v in h)<p_xmax
                 and min(v[1] for v in h)>p_zmin and max(v[1] for v in h)<p_zmax
                 and abs(signed_area(h))/(UNITS*UNITS)>=20.0]
    result=kept_outers+kept_inners

    overlap=polygons('intersection',result,native)
    overlap_area=sum(signed_area(p) for p in overlap)/(UNITS*UNITS)
    if abs(overlap_area)>.01:
        raise ValueError(f'Continental fill overlaps physical coast: {overlap_area}')
    return result,back


def _prepare_relief_context(source_root, native, water, heights, tx_map, tz_map):
    """Build shared stock/coastal height field and UV/material lookup over full continental fill."""
    from prepare_seamless_sea_assets import components as gm_components
    path='RESOURCE/MODELS/WorldMap/islands/mein.gm'
    original=source(source_root,path).read_bytes();g=parse_gm(original)
    continent_objs={i for i,o in enumerate(g['objects']) if _name(g['strings'],o[1]).casefold()=='america'}
    admitted_faces={f for c in gm_components(original) if continent_objs.intersection(c['objects'])
                    for a,b in c['face_ranges'] for f in range(a,b)}
    rows=[];subjects=[]
    for obj in g['objects']:
        texture=g['textures'][g['materials'][obj[12]][10]].casefold()
        if texture not in ('continent1.tga','continent2.tga','continent3.tga'):
            continue
        for j,triangle in enumerate(vertices(g,obj)):
            if (obj[9]+j) not in admitted_faces:
                continue
            poly=clip(list(triangle),1,0.,True)
            for i in range(1,len(poly)-1):
                face=(poly[0],poly[i],poly[i+1])
                points=[(round(v[0]*UNITS),round(v[2]*UNITS)) for v in face]
                if abs(signed_area(points))<1:
                    continue
                if signed_area(points)<0:
                    points.reverse()
                rows.append((obj,face));subjects.append(points)
    stock=polygons('union',subjects)
    fill,back=inland_boundary(stock,native,water)
    clipped_all=polygons('clip-mesh',subjects,fill)

    buckets={};step=32.
    mainland_faces={piece[0][0] for piece in clipped_all}
    for index,(obj,tri) in enumerate(rows):
        if index not in mainland_faces:
            continue
        for x in range(math.floor(min(v[0] for v in tri)/step),math.floor(max(v[0] for v in tri)/step)+1):
            for z in range(math.floor(min(v[2] for v in tri)/step),math.floor(max(v[2] for v in tri)/step)+1):
                buckets.setdefault((x,z),set()).add(index)

    def triangle_tail(tri):
        return (tri[0],)

    def nearest(p):
        key=(math.floor(p[0]/step),math.floor(p[1]/step));found=set()
        for r in range(128):
            for x in range(-r,r+1):
                for z in ({-r,r} if abs(x)!=r else range(-r,r+1)):
                    found.update(buckets.get((key[0]+x,key[1]+z),()))
            if found:
                break
        if not found:
            raise ValueError('Continental texture source outside finite search')
        def distance(index):
            tri=rows[index][1];w=weights(p,tri)
            if w is not None and min(w)>=0:
                return 0.
            best=math.inf
            for a,b in zip(tri,tri[1:]+triangle_tail(tri)):
                dx,dz=b[0]-a[0],b[2]-a[2];length=dx*dx+dz*dz
                t=max(0.,min(1.,((p[0]-a[0])*dx+(p[1]-a[2])*dz)/length)) if length else 0.
                best=min(best,(p[0]-a[0]-t*dx)**2+(p[1]-a[2]-t*dz)**2)
            return best
        return rows[min(found,key=lambda i:(distance(i),i))]

    stock_heights={}
    for piece in clipped_all:
        triangle=rows[piece[0][0]][1]
        for x,z in piece[1:]:
            height=interpolate((x/UNITS,z/UNITS),triangle)[1]
            stock_heights[(x,z)]=max(stock_heights.get((x,z),-math.inf),height)

    back_blend=36.
    back_segments={}
    back_edge_set=set()
    for a,b in zip(back,back[1:]):
        back_edge_set.add((a,b));back_edge_set.add((b,a))
        for x in range(math.floor(min(a[0],b[0])/UNITS/back_blend)-1,math.floor(max(a[0],b[0])/UNITS/back_blend)+2):
            for z in range(math.floor(min(a[1],b[1])/UNITS/back_blend)-1,math.floor(max(a[1],b[1])/UNITS/back_blend)+2):
                back_segments.setdefault((x,z),[]).append((a,b))

    def back_distance_and_height(x,z):
        best=math.inf;height=None
        for a,b in back_segments.get((math.floor(x/back_blend),math.floor(z/back_blend)),()):
            ax,az=a[0]/UNITS,a[1]/UNITS;dx,dz=(b[0]-a[0])/UNITS,(b[1]-a[1])/UNITS
            length=dx*dx+dz*dz
            t=max(0.,min(1.,((x-ax)*dx+(z-az)*dz)/length)) if length else 0.
            dist=math.hypot(x-ax-t*dx,z-az-t*dz)
            if dist<best:
                best=dist
                if dist<back_blend:
                    height=heights.get(a,0.)*(1.-t)+heights.get(b,0.)*t
        return best,height

    # Index true sea/lake shorelines of fill (excluding back seam and outer mein.gm map-frame cuts).
    shore_scan=20.
    shore_segments={}
    for poly in fill:
        for a,b in zip(poly,poly[1:]+poly[:1]):
            if (a,b) in back_edge_set:
                continue
            ax,az=a[0]/UNITS,a[1]/UNITS;bx,bz=b[0]/UNITS,b[1]/UNITS
            mx,mz=.5*(ax+bx),.5*(az+bz)
            if min(ax,bx)<-2004. or max(ax,bx)>1117.5 or min(az,bz)<-1754.5:
                continue
            d_back,_=back_distance_and_height(mx,mz)
            if d_back<.08:
                continue
            for gx in range(math.floor(min(ax,bx)/shore_scan)-1,math.floor(max(ax,bx)/shore_scan)+2):
                for gz in range(math.floor(min(az,bz)/shore_scan)-1,math.floor(max(az,bz)/shore_scan)+2):
                    shore_segments.setdefault((gx,gz),[]).append((ax,az,bx-ax,bz-az))

    def shore_distance(x,z):
        best=shore_scan
        for ax,az,dx,dz in shore_segments.get((math.floor(x/shore_scan),math.floor(z/shore_scan)),()):
            length=dx*dx+dz*dz
            t=max(0.,min(1.,((x-ax)*dx+(z-az)*dz)/length)) if length else 0.
            dist=math.hypot(x-ax-t*dx,z-az-t*dz)
            if dist<best:
                best=dist
        return best

    relief={}

    def height_at(x,z,grid_key=None):
        key=struct.pack('<2f',x-tx_map,z-tz_map)
        if key in relief:
            return relief[key]
        if grid_key is None:
            grid_key=(round(x*UNITS),round(z*UNITS))
        in_stock=(grid_key in stock_heights)
        if in_stock:
            h=max(0.,stock_heights[grid_key])
        else:
            triangle=nearest((x,z))[1]
            h=max(0.,interpolate(closest_point((x,z),triangle),triangle)[1])

        d_shore=shore_distance(x,z)
        d_back,h_back=back_distance_and_height(x,z)
        noise=_coastal_relief_noise(x,z)

        cove_wave=math.sin(x*0.145-z*0.118+0.6)*math.cos(x*0.092+z*0.163-1.1)
        is_cove=max(0.,cove_wave-0.38)/0.62
        cliff_span=2.4+3.8*is_cove

        if d_shore>0.02:
            t_cliff=min(1.,d_shore/cliff_span)
            t_cliff=1.-(1.-t_cliff)**2.4
            t_inland=min(1.,d_shore/16.0)
            t_inland=t_inland*t_inland*(3.-2.*t_inland)
            bluff_h=(0.95+0.65*(1.-is_cove)+0.55*max(-0.55,noise))*t_cliff
            cordillera_h=(1.45+0.95*max(-0.4,noise))*t_inland
            min_continental_h=max(bluff_h,cordillera_h)
            if not in_stock or d_shore>3.5:
                h=max(h,min_continental_h)
            else:
                h=max(h,bluff_h*0.92)
        else:
            h=0.0

        if d_shore<cliff_span:
            ws=d_shore/cliff_span
            ws=ws*(2.-ws) if is_cove<0.25 else ws*ws*(3.-2.*ws)
            h*=ws

        if h_back is not None and d_back<back_blend:
            local_back_span=back_blend if h_back>=0.35 else (1.8+96.0*max(0.,h_back))
            eff_span=min(local_back_span,d_back+d_shore) if d_shore<shore_scan else local_back_span
            wb=1. if eff_span<=1e-4 else min(1.,d_back/eff_span)
            wb=wb*wb*(3.-2.*wb)
            h_ridge_bridge=max(h, max(0.85, h_back*0.72) + 0.45*noise) if d_shore>3.0 else h
            target_h=h_ridge_bridge if not in_stock else max(h, h_ridge_bridge*0.65)
            h=h_back*(1.-wb)+target_h*wb

        relief[key]=max(0.,h)
        return relief[key]

    return {'path':path,'original':original,'g':g,'rows':rows,'subjects':subjects,'stock':stock,
            'fill':fill,'back':back,'nearest':nearest,'height_at':height_at,
            'back_distance':lambda x,z:back_distance_and_height(x,z)[0],
            'shore_distance':shore_distance}


def _interior_floor_y_chart(x_map, z_map):
    """Coplanar downward-normal sub-surface floor inside [0.0, 0.5] for WdmIslands::AddEdges."""
    return .25


def _subdivide_manifold(tris_int, should_split, passes=3):
    """Conforming midpoint subdivision: shared edges make identical split decisions (zero T-junctions)."""
    current=list(tris_int)
    for _ in range(passes):
        nxt=[];any_split=False
        for tri in current:
            v0,v1,v2=tri
            s01=should_split(v0,v1)
            s12=should_split(v1,v2)
            s20=should_split(v2,v0)
            cnt=int(s01)+int(s12)+int(s20)
            if cnt==0:
                nxt.append(tri);continue
            any_split=True
            mid=lambda a,b:((a[0]+b[0])//2,(a[1]+b[1])//2)
            if cnt==3:
                m01,m12,m20=mid(v0,v1),mid(v1,v2),mid(v2,v0)
                nxt.extend(((v0,m01,m20),(m01,v1,m12),(m20,m12,v2),(m01,m12,m20)))
            elif cnt==1:
                if s12:v0,v1,v2=v1,v2,v0
                elif s20:v0,v1,v2=v2,v0,v1
                m01=mid(v0,v1)
                nxt.extend(((v0,m01,v2),(m01,v1,v2)))
            else:
                if not s01:v0,v1,v2=v1,v2,v0
                elif not s12:v0,v1,v2=v2,v0,v1
                m01,m12=mid(v0,v1),mid(v1,v2)
                if math.dist(m01,v2)<=math.dist(v0,m12):
                    nxt.extend(((v0,m01,v2),(m01,m12,v2),(m01,v1,m12)))
                else:
                    nxt.extend(((v0,m01,m12),(v0,m12,v2),(m01,v1,m12)))
        current=nxt
        if not any_split:
            break
    return current


def _area_3d_sq(tri):
    a,b,c=tri
    ux,uy,uz=b[0]-a[0],b[1]-a[1],b[2]-a[2]
    vx,vy,vz=c[0]-a[0],c[1]-a[1],c[2]-a[2]
    nx,ny,nz=uy*vz-uz*vy,uz*vx-ux*vz,ux*vy-uy*vx
    return nx*nx+ny*ny+nz*nz


def _spatial_bsp_collision(triangles):
    """Compile O(N log N) 3D k-d + triangle-plane BSP via seamless_sea_bsp.cpp."""
    cpp=ROOT/'tools/seamless_sea_bsp.cpp'
    compiler=subprocess.check_output(['/usr/bin/c++','--version']).splitlines()[0]
    key=sha(cpp.read_bytes()+compiler+b'-std=c++17 -O2')
    directory=OUTPUT/'chart'
    directory.mkdir(parents=True,exist_ok=True)
    executable=directory/('bsp-'+key[:16])
    if not executable.is_file():
        subprocess.run(['/usr/bin/c++','-std=c++17','-O2',str(cpp),'-o',str(executable)],check=True,timeout=120)
    pack_tri=struct.Struct('<9f').pack
    payload=b''.join(pack_tri(t[0][0],t[0][1],t[0][2],t[1][0],t[1][1],t[1][2],t[2][0],t[2][1],t[2][2])
                     for t in triangles)
    if not payload:
        raise ValueError('Empty collision triangle set')
    content=struct.pack('<I',len(triangles))+payload
    identity=sha(b'bsp:'+content+key.encode())
    src_path,target=directory/(identity+'.bspin'),directory/(identity+'.bspout')
    if not target.is_file():
        src_path.write_bytes(content)
        try:
            subprocess.run([str(executable),str(src_path),str(target)],check=True,timeout=120)
        finally:
            src_path.unlink(missing_ok=True)
    blob=target.read_bytes()
    if len(blob)<12:
        raise ValueError('Truncated BSP output')
    _,nverts,ntris=struct.unpack_from('<3i',blob,0)
    if ntris<=0 or nverts!=ntris*3:
        raise ValueError('Invalid BSP header counts')
    return blob,ntris


def _patch_model_spatial_bsp(template, groups, *, collision_faces=None, include_bsp=True):
    """Pack GM render buffers (preserving 3D walls + exact per-object frustum spheres) and spatial BSP."""
    g=parse_gm(template)
    h=list(g['header'])
    objects=[];buffers=[];indices=[];triangles=[];positions=[]
    cumulative=0
    group_items=list(groups.values())
    bsp_blob=b'';bsp_count=0
    for group_idx,(obj,faces) in enumerate(group_items):
        typ=g['buffers'][obj[7]]['type']
        fmt=struct.Struct('<6fI'+'f'*((g['buffers'][obj[7]]['stride']-28)//4))
        raw=[];rounded=[];obj_pos=[]
        for face in faces:
            tri=[]
            for v in face:
                packed=fmt.pack(*v)
                raw.append(packed)
                tri.append(fmt.unpack(packed))
            if _area_3d_sq(tri)>1e-10:
                rounded.append(tuple(tri))
                obj_pos.extend(v[:3] for v in tri)
            else:
                del raw[-3:]
        if not rounded:
            continue
        count=len(rounded)*3
        if count>=60000:
            raise ValueError('Local terrain vertex capacity exceeded')
        olow=[min(v[i] for v in obj_pos) for i in range(3)]
        ohigh=[max(v[i] for v in obj_pos) for i in range(3)]
        ocenter=[.5*(a+b) for a,b in zip(olow,ohigh)]
        oradius=max(math.dist(v,ocenter) for v in obj_pos)
        row=list(obj)
        row[3:7]=[*ocenter,oradius]
        row[7],row[8],row[9],row[10],row[11]=len(buffers),len(rounded),len(indices),count,0
        row[13:21]=[-1]*8
        cumulative+=len(rounded)
        row[-1]=cumulative
        objects.append(row)
        buffers.append((typ,b''.join(raw)))
        indices.extend((i,i+1,i+2) for i in range(0,count,3))
        triangles.extend(rounded)
        positions.extend(obj_pos)
    if not objects:
        raise ValueError('Model has zero non-degenerate render objects')
    if include_bsp:
        bsp_blob,bsp_count=_spatial_bsp_collision(triangles if collision_faces is None else collision_faces)
        objects[-1][-1]=max(objects[-1][-1],bsp_count)
    packed_objects=b''.join(OBJECT.pack(*row) for row in objects)
    low=[min(v[i] for v in positions) for i in range(3)]
    high=[max(v[i] for v in positions) for i in range(3)]
    center=[.5*(a+b) for a,b in zip(low,high)]
    radius=max(math.dist(v,center) for v in positions)
    h[1]=(h[1]|2) if include_bsp else (h[1]&~2)
    h[6:11]=[0,0,len(objects),len(indices),len(buffers)]
    h[11:18]=[*(b-a for a,b in zip(low,high)),*center,radius]
    metadata_end=g['materials_offset']+h[5]*MATERIAL.size
    return (HEADER.pack(*h)+template[HEADER.size:metadata_end]+packed_objects+
            b''.join(struct.pack('<3H',*tri) for tri in indices)+
            b''.join(struct.pack('<2i',typ,len(raw)) for typ,raw in buffers)+
            b''.join(raw for _,raw in buffers)+bsp_blob)


def _render_only_model(template, groups):
    return _patch_model_spatial_bsp(template,groups,include_bsp=False)


def prepare_sea_mainland_closure(source_root, body_to_atlas, sea_models, terrain_template, refl_template,
                                 *, terrain_models=(), fort_models=()):
    """Build watertight 3D sea continental terrain + reflection children for SeamlessSea/Mainland."""
    if any(abs(a-b)>1e-9 for a,b in zip(body_to_atlas[:4],(1.,0.,0.,1.))):
        raise ValueError('3D Mainland closure requires unrotated Mainland body frame')
    tx_m,tz_m=body_to_atlas[4],body_to_atlas[5]
    tx_map,tz_map=tx_m/50.,tz_m/50.
    native,water,heights=_sea_models_surface(sea_models,body_to_atlas)
    ctx=_prepare_relief_context(source_root,native,water,heights,tx_map,tz_map)

    x0,z0,x1,z1=SEA_CLOSURE_BOUNDS
    box_rect=[(round(x0*UNITS),round(z0*UNITS)),(round(x1*UNITS),round(z0*UNITS)),
              (round(x1*UNITS),round(z1*UNITS)),(round(x0*UNITS),round(z1*UNITS))]
    fill_sea=polygons('intersection',ctx['fill'],[box_rect])
    clipped_sea=polygons('clip-mesh',ctx['subjects'],fill_sea)
    gap_sea=polygons('difference',fill_sea,ctx['stock'])
    missing_sea=polygons('triangulate',gap_sea)

    base_tris=[]
    for piece in clipped_sea:
        pts=list(piece[1:])
        if len(pts)==3 and abs(signed_area(pts))>=1:
            if signed_area(pts)>0:pts.reverse()
            base_tris.append(tuple(pts))
    for piece in missing_sea:
        pts=list(piece)
        if len(pts)==3 and abs(signed_area(pts))>=1:
            if signed_area(pts)>0:pts.reverse()
            base_tris.append(tuple(pts))

    height_at=ctx['height_at']
    back_dist=ctx['back_distance']
    shore_dist=ctx['shore_distance']

    def split_rule(max_near, max_mid, max_far):
        def check(a,b):
            length=math.hypot(b[0]-a[0],b[1]-a[1])/UNITS
            if length<=max_near:
                return False
            if length>max_far:
                return True
            mx,mz=.5*(a[0]+b[0])/UNITS,.5*(a[1]+b[1])/UNITS
            near_d=min(back_dist(mx,mz),shore_dist(mx,mz))
            if near_d<8.5:
                return length>max_near
            if near_d<22.0:
                return length>max_mid
            return False
        return check

    sea_tris=_subdivide_manifold(base_tris,split_rule(2.4,6.5,48.0),passes=3)
    refl_tris=_subdivide_manifold(base_tris,split_rule(5.5,11.0,56.0),passes=2)

    def build_top_geometry(tris_list):
        pos_cache={}
        normals=defaultdict(lambda:[0.,0.,0.])
        valid_tris=[]
        for tri in tris_list:
            p3=[]
            for pt in tri:
                if pt not in pos_cache:
                    xm,zm=pt[0]/UNITS,pt[1]/UNITS
                    ym=height_at(xm,zm,pt)
                    pos_cache[pt]=((xm-tx_map)*50.,ym*50.,(zm-tz_map)*50.)
                p3.append(pos_cache[pt])
            a,b,c=p3
            ux,uy,uz=b[0]-a[0],b[1]-a[1],b[2]-a[2]
            vx,vy,vz=c[0]-a[0],c[1]-a[1],c[2]-a[2]
            nx,ny,nz=uy*vz-uz*vy,uz*vx-ux*vz,ux*vy-uy*vx
            if nx*nx+ny*ny+nz*nz<1e-6:
                continue
            if ny<0.:
                tri=(tri[0],tri[2],tri[1])
                p3=(p3[0],p3[2],p3[1])
                nx,ny,nz=-nx,-ny,-nz
            for pt in tri:
                acc=normals[pt];acc[0]+=nx;acc[1]+=ny;acc[2]+=nz
            valid_tris.append((tri,p3,(nx,ny,nz)))
        norm_cache={}
        for pt,acc in normals.items():
            l=math.sqrt(acc[0]*acc[0]+acc[1]*acc[1]+acc[2]*acc[2])
            norm_cache[pt]=(acc[0]/l,acc[1]/l,acc[2]/l) if l>1e-9 else (0.,1.,0.)
        return valid_tris,pos_cache,norm_cache

    valid_sea,pos_sea,norm_sea=build_top_geometry(sea_tris)
    valid_refl,pos_refl,norm_refl=build_top_geometry(refl_tris)

    tg=parse_gm(terrain_template)
    pb_objs={tg['textures'][tg['materials'][o[12]][10]].casefold():o for o in tg['objects']
             if tg['buffers'][o[7]]['stride']==36}
    jungle_obj=pb_objs['jungle1.tga']
    rock_obj=pb_objs['rockk4.tga']
    rock5_obj=pb_objs.get('rockk5.tga',rock_obj)
    rock2_obj=pb_objs.get('rockk2.tga',rock_obj)
    beach_obj=pb_objs.get('beach1.tga',rock_obj)

    rg=parse_gm(refl_template)
    refl_objs={rg['textures'][rg['materials'][o[12]][10]].casefold():o for o in rg['objects']
               if rg['buffers'][o[7]]['stride']==36}
    refl_jungle=refl_objs['jungle1.tga']
    refl_rock=refl_objs['rockk4.tga']

    uv_scale=.0042
    neutral=0xff7f7f7f

    def classify_coastal_material(p3, fny, cx_map, cz_map, d_shore):
        min_y=min(p[1] for p in p3)
        max_y=max(p[1] for p in p3)
        band=_coastal_relief_noise(cx_map*1.35+7.1, cz_map*1.35-4.3)
        if d_shore<4.5 and max_y<6.5 and fny>=0.86 and band>0.22:
            return 'beach'
        rock_ceiling=24.0+18.0*max(0.,-band) if d_shore<7.5 else 8.0
        if min_y<rock_ceiling or fny<0.87:
            if fny<0.68 or (d_shore<3.5 and band<-0.18):
                return 'rock5'
            if band>0.16 and min_y>6.0:
                return 'rock2'
            return 'rock'
        return 'jungle'

    terrain_buckets=defaultdict(list)
    collision_faces=[]

    for tri,p3,fn in valid_sea:
        fl=math.sqrt(fn[0]*fn[0]+fn[1]*fn[1]+fn[2]*fn[2])
        fny=fn[1]/fl if fl>1e-9 else 1.
        min_y=min(p[1] for p in p3)
        cx_map=(tri[0][0]+tri[1][0]+tri[2][0])/(3.*UNITS)
        cz_map=(tri[0][1]+tri[1][1]+tri[2][1])/(3.*UNITS)
        d_sh=shore_dist(cx_map,cz_map)
        tag=classify_coastal_material(p3,fny,cx_map,cz_map,d_sh)
        verts=tuple((p[0],p[1],p[2],*norm_sea[pt],neutral,p[0]*uv_scale,p[2]*uv_scale)
                    for pt,p in zip(tri,p3))
        terrain_buckets[tag].append(verts)
        if min_y<160. or d_sh<16. or back_dist(cx_map,cz_map)<12.:
            collision_faces.append(p3)

    refl_buckets=defaultdict(list)
    for tri,p3,fn in valid_refl:
        fl=math.sqrt(fn[0]*fn[0]+fn[1]*fn[1]+fn[2]*fn[2])
        fny=fn[1]/fl if fl>1e-9 else 1.
        cx_map=(tri[0][0]+tri[1][0]+tri[2][0])/(3.*UNITS)
        cz_map=(tri[0][1]+tri[1][1]+tri[2][1])/(3.*UNITS)
        d_sh=shore_dist(cx_map,cz_map)
        mtag=classify_coastal_material(p3,fny,cx_map,cz_map,d_sh)
        tag='jungle' if mtag=='jungle' else 'rock'
        verts=tuple((p[0],p[1],p[2],*norm_refl[pt],neutral,p[0]*uv_scale,p[2]*uv_scale)
                    for pt,p in zip(tri,p3))
        refl_buckets[tag].append(verts)

    # Extract exact manifold boundary edges from subdivided top surface (zero T-junctions).
    directed_edges={}
    for tri,p3,_ in valid_sea:
        for k in range(3):
            u,v=tri[k],tri[(k+1)%3]
            directed_edges[(u,v)]=(p3[k],p3[(k+1)%3])

    bottom_y=-25.0
    shelf_out=65.0
    for (u,v),(pu,pv) in directed_edges.items():
        if (v,u) in directed_edges:
            continue
        dx,dz=pv[0]-pu[0],pv[2]-pu[2]
        seg_len=math.hypot(dx,dz)
        if seg_len<1e-3:
            continue
        # Top triangles have clockwise (X,+Z) upward winding, so outward normal is (-dz, 0, +dx).
        ox,oz=-dz/seg_len,dx/seg_len
        bu=(pu[0],bottom_y,pu[2]);bv=(pv[0],bottom_y,pv[2])
        u_dist=seg_len*uv_scale
        v_top_u=pu[1]*uv_scale;v_top_v=pv[1]*uv_scale;v_bot=bottom_y*uv_scale
        c1=((pv[0],pv[1],pv[2],ox,0.,oz,neutral,0.,v_top_v),
            (pu[0],pu[1],pu[2],ox,0.,oz,neutral,u_dist,v_top_u),
            (bu[0],bu[1],bu[2],ox,0.,oz,neutral,u_dist,v_bot))
        c2=((pv[0],pv[1],pv[2],ox,0.,oz,neutral,0.,v_top_v),
            (bu[0],bu[1],bu[2],ox,0.,oz,neutral,u_dist,v_bot),
            (bv[0],bv[1],bv[2],ox,0.,oz,neutral,0.,v_bot))
        terrain_buckets['rock'].extend((c1,c2))
        collision_faces.extend((((pv[0],pv[1],pv[2]),(pu[0],pu[1],pu[2]),bu),
                                ((pv[0],pv[1],pv[2]),bu,bv)))

        ux,uz=u[0]/UNITS,u[1]/UNITS
        vx,vz=v[0]/UNITS,v[1]/UNITS
        on_box=(min(abs(ux-x0),abs(ux-x1),abs(uz-z0),abs(uz-z1),
                    abs(vx-x0),abs(vx-x1),abs(vz-z0),abs(vz-z1))<.35)
        mx,mz=.5*(ux+vx),.5*(uz+vz)
        if not on_box and max(pu[1],pv[1])<=1.5 and back_dist(mx,mz)>.15:
            su=(pu[0]+ox*shelf_out,bottom_y,pu[2]+oz*shelf_out)
            sv=(pv[0]+ox*shelf_out,bottom_y,pv[2]+oz*shelf_out)
            sn_len=math.hypot(25.0,shelf_out)
            snx,sny,snz=ox*(25.0/sn_len),shelf_out/sn_len,oz*(25.0/sn_len)
            s1=((pv[0],pv[1],pv[2],snx,sny,snz,neutral,pv[0]*uv_scale,pv[2]*uv_scale),
                (pu[0],pu[1],pu[2],snx,sny,snz,neutral,pu[0]*uv_scale,pu[2]*uv_scale),
                (su[0],su[1],su[2],snx,sny,snz,neutral,su[0]*uv_scale,su[2]*uv_scale))
            s2=((pv[0],pv[1],pv[2],snx,sny,snz,neutral,pv[0]*uv_scale,pv[2]*uv_scale),
                (su[0],su[1],su[2],snx,sny,snz,neutral,su[0]*uv_scale,su[2]*uv_scale),
                (sv[0],sv[1],sv[2],snx,sny,snz,neutral,sv[0]*uv_scale,sv[2]*uv_scale))
            terrain_buckets['beach'].extend((s1,s2))

    # Exact 3D open-edge sealer across authored terrain models (eliminates all T-junction slits
    # and internal step cuts along Mainland.gm, Beliz_north_coast, Caracas, Maracaibo, etc.).
    if terrain_models:
        q3=lambda p:(round(p[0]*10),round(p[1]*10),round(p[2]*10))
        edge_counts=defaultdict(int)
        authored_edges=[]

        def register_tri_edges(p0,p1,p2,record_authored=False):
            qs=(q3(p0),q3(p1),q3(p2))
            if qs[0]==qs[1] or qs[1]==qs[2] or qs[2]==qs[0]:
                return
            pts=(p0,p1,p2)
            for k in range(3):
                qu,qv=qs[k],qs[(k+1)%3]
                key=(qu,qv) if qu<qv else (qv,qu)
                edge_counts[key]+=1
                if record_authored:
                    authored_edges.append((key,pts[k],pts[(k+1)%3]))

        for data,l2b in terrain_models:
            a,b,c,d,lx,lz=l2b
            gm=parse_gm(data)
            for obj in gm['objects']:
                if not (obj[2]&1) or obj[8]==0:
                    continue
                oname=_name(gm['strings'],obj[1]).casefold()
                tex=Path(gm['textures'][gm['materials'][obj[12]][10]].replace('\\','/')).name.casefold()
                if oname in ('seabed','cumana','maracaibo') or 'bridgetown' in tex:
                    continue
                for t in vertices(gm,obj):
                    p0=(a*t[0][0]+b*t[0][2]+lx,t[0][1],c*t[0][0]+d*t[0][2]+lz)
                    p1=(a*t[1][0]+b*t[1][2]+lx,t[1][1],c*t[1][0]+d*t[1][2]+lz)
                    p2=(a*t[2][0]+b*t[2][2]+lx,t[2][1],c*t[2][0]+d*t[2][2]+lz)
                    register_tri_edges(p0,p1,p2,record_authored=True)

        for data,l2b in fort_models:
            a,b,c,d,lx,lz=l2b
            gm=parse_gm(data)
            for obj in gm['objects']:
                if not (obj[2]&1) or obj[8]==0:
                    continue
                for t in vertices(gm,obj):
                    p0=(a*t[0][0]+b*t[0][2]+lx,t[0][1],c*t[0][0]+d*t[0][2]+lz)
                    p1=(a*t[1][0]+b*t[1][2]+lx,t[1][1],c*t[1][0]+d*t[1][2]+lz)
                    p2=(a*t[2][0]+b*t[2][2]+lx,t[2][1],c*t[2][0]+d*t[2][2]+lz)
                    register_tri_edges(p0,p1,p2,record_authored=False)

        for faces in terrain_buckets.values():
            for face in faces:
                register_tri_edges(face[0][:3],face[1][:3],face[2][:3],record_authored=False)

        for key,pu,pv in authored_edges:
            if edge_counts[key]!=1 or max(pu[1],pv[1])<=.25:
                continue
            dx,dz=pv[0]-pu[0],pv[2]-pu[2]
            seg_len=math.hypot(dx,dz)
            if seg_len>1e-3:
                ox,oz=-dz/seg_len,dx/seg_len
            else:
                ox,oz=0.,1.
            bu=(pu[0],bottom_y,pu[2]);bv=(pv[0],bottom_y,pv[2])
            u_dist=max(.1,seg_len)*uv_scale
            v_top_u=pu[1]*uv_scale;v_top_v=pv[1]*uv_scale;v_bot=bottom_y*uv_scale
            tag='jungle' if min(pu[1],pv[1])>65. else 'rock'
            sc1=((pv[0],pv[1],pv[2],ox,0.,oz,neutral,0.,v_top_v),
                 (pu[0],pu[1],pu[2],ox,0.,oz,neutral,u_dist,v_top_u),
                 (bu[0],bu[1],bu[2],ox,0.,oz,neutral,u_dist,v_bot))
            sc2=((pv[0],pv[1],pv[2],ox,0.,oz,neutral,0.,v_top_v),
                 (bu[0],bu[1],bu[2],ox,0.,oz,neutral,u_dist,v_bot),
                 (bv[0],bv[1],bv[2],ox,0.,oz,neutral,0.,v_bot))
            terrain_buckets[tag].extend((sc1,sc2))
            if max(pu[1],pv[1])>1.0:
                rbu=(pu[0],0.,pu[2]);rbv=(pv[0],0.,pv[2])
                rc1=((pv[0],max(0.,pv[1]),pv[2],ox,0.,oz,neutral,0.,max(0.,v_top_v)),
                     (pu[0],max(0.,pu[1]),pu[2],ox,0.,oz,neutral,u_dist,max(0.,v_top_u)),
                     (rbu[0],0.,rbu[2],ox,0.,oz,neutral,u_dist,0.))
                rc2=((pv[0],max(0.,pv[1]),pv[2],ox,0.,oz,neutral,0.,max(0.,v_top_v)),
                     (rbu[0],0.,rbu[2],ox,0.,oz,neutral,u_dist,0.),
                     (rbv[0],0.,rbv[2],ox,0.,oz,neutral,0.,0.))
                refl_buckets[tag].extend((rc1,rc2))

    collision_faces=[tri for tri in collision_faces if _area_3d_sq(tri)>=1e-4]
    obj_lookup={'jungle':jungle_obj,'rock':rock_obj,'rock5':rock5_obj,'rock2':rock2_obj,'beach':beach_obj}
    terrain_groups={}
    for tag,faces in terrain_buckets.items():
        base_obj=obj_lookup[tag]
        for chunk_idx in range(0,len(faces),18000):
            terrain_groups[(tag,chunk_idx//18000)]=(base_obj,faces[chunk_idx:chunk_idx+18000])
    terrain_gm=_patch_model_spatial_bsp(terrain_template,terrain_groups,collision_faces=collision_faces)

    refl_lookup={'jungle':refl_jungle,'rock':refl_rock}
    refl_groups={}
    for tag,faces in refl_buckets.items():
        base_obj=refl_lookup[tag]
        for chunk_idx in range(0,len(faces),18000):
            refl_groups[(tag,chunk_idx//18000)]=(base_obj,faces[chunk_idx:chunk_idx+18000])
    refl_gm=_render_only_model(refl_template,refl_groups)
    return terrain_gm,refl_gm


def _chart_collision_faces_from_footprint(footprint_polys, tx=0., tz=0.):
    """Outward walls (y=0..0.48) + downward-normal (v.y < 0) interior floor for WdmIslands::AddEdges."""
    walls=[]
    for polygon in footprint_polys:
        for a,b in zip(polygon,polygon[1:]+polygon[:1]):
            a3=(a[0]/UNITS-tx,0.,a[1]/UNITS-tz)
            b3=(b[0]/UNITS-tx,0.,b[1]/UNITS-tz)
            if math.dist(a3,b3)<1e-5:
                continue
            c3=(b3[0],.48,b3[2]);d3=(a3[0],.48,a3[2])
            # Clipper2 outer contours are CCW and holes are CW in (X,+Z), so land is on the left
            # (-dz, +dx) and water is on the right (+dz, -dx). Winding (b3,a3,d3), (b3,d3,c3) yields
            # v = (a3-b3)^(d3-a3) = (+0.48*dz, 0, -0.48*dx) pointing outward into water (d > 0).
            walls.extend(((b3,a3,d3),(b3,d3,c3)))

    interior_floors=[]
    for tri in polygons('triangulate',footprint_polys):
        if len(tri)!=3:
            continue
        pts=list(tri)
        # CCW in (X,+Z) (signed_area > 0) gives v = (p1-p0)^(p2-p1) with v.y < 0 (downward normal),
        # so for curPos.y == 0.0f in WdmIslands::AddEdges, d = -v.y * y_floor > 0 everywhere inside land.
        if signed_area(pts)<0:
            pts.reverse()
        face_3d=tuple((p[0]/UNITS-tx,_interior_floor_y_chart(p[0]/UNITS,p[1]/UNITS),p[1]/UNITS-tz) for p in pts)
        if _area_3d_sq(face_3d)>=1e-8:
            interior_floors.append(face_3d)
    return walls,interior_floors


def reinforce_chart_collisions(files, prepared):
    """Ensure 100% solid WdmIslands::CollisionTest across all 19 bodies in SeamlessSeaChart."""
    summary={}
    for body,tree in sorted(prepared['model_trees'].items()):
        root_name='RESOURCE/MODELS/SeamlessSeaChart/'+Path(tree['terrain']['path']).name
        paths_2d=[]

        def collect_gm(gm_key):
            if gm_key not in files:
                return
            lname=Path(gm_key).name.casefold()
            if 'seabed' in lname or lname=='mainland_inland.gm':
                return
            data=files[gm_key]
            g=parse_gm(data)
            for obj in g['objects']:
                if not (obj[2]&1) or obj[8]==0:
                    continue
                if _name(g['strings'],obj[1]).casefold()=='seabed':
                    continue
                for tri in vertices(g,obj):
                    poly=clip(list(tri),1,0.,True)
                    if len(poly)<3:
                        continue
                    pts=[(round(p[0]*UNITS),round(p[2]*UNITS)) for p in poly]
                    area=signed_area(pts)
                    if abs(area)<1:
                        continue
                    if area<0:
                        pts.reverse()
                    paths_2d.append(pts)
            stem=Path(gm_key).stem
            for row in labels(data):
                if row['group'].casefold()=='geometry':
                    child_key='RESOURCE/MODELS/SeamlessSeaChart/'+stem+'_'+row['name']+'.gm'
                    collect_gm(child_key)

        collect_gm(root_name)
        if not paths_2d:
            continue
        footprint=polygons('union',paths_2d)
        walls,floors=_chart_collision_faces_from_footprint(footprint,0.,0.)

        root_data=files[root_name]
        rg=parse_gm(root_data)
        combined=[t for t in (walls+floors) if _area_3d_sq(t)>=1e-8]
        bsp_blob,bsp_count=_spatial_bsp_collision(combined)
        patched=bytearray(root_data[:rg['parsed_end']])
        h=list(rg['header'])
        h[1]|=2
        HEADER.pack_into(patched,0,*h)
        if rg['objects']:
            last_idx=len(rg['objects'])-1
            last_obj=list(rg['objects'][last_idx])
            last_obj[-1]=max(last_obj[-1],bsp_count)
            OBJECT.pack_into(patched,rg['objects_offset']+last_idx*OBJECT.size,*last_obj)
        files[root_name]=bytes(patched)+bsp_blob
        summary[body]={'walls':len(walls),'interior_floors':len(floors),'total_bsp_faces':bsp_count}
    return summary


def prepare_mainland(source_root, files, prepared):
    """Retain stock inland relief/materials; attach it behind the native coast.

    When 3D sea Mainland already includes terrain_inland over SEA_CLOSURE_BOUNDS,
    this emits the complementary outer continent (fill \\ SEA_CLOSURE_BOUNDS) with
    matching heights and full interior collision so chart and sea partition cleanly.
    """
    frame=prepared['atlas_frames']['bodies']['Mainland']['body_to_atlas']
    if any(abs(a-b)>1e-9 for a,b in zip(frame[:4],(1.,0.,0.,1.))):
        raise ValueError('Continental fill requires the declared unrotated Mainland frame')
    tx,tz=frame[4]/50.,frame[5]/50.
    native,water,heights=mainland_surface(files,prepared,exclude_generated=True)
    ctx=_prepare_relief_context(source_root,native,water,heights,tx,tz)

    has_sea_closure=any(c.get('label')=='terrain_inland'
                        for c in prepared['model_trees']['Mainland']['terrain'].get('children',[]))
    target_fill=ctx['fill']
    if has_sea_closure:
        x0,z0,x1,z1=SEA_CLOSURE_BOUNDS
        box_rect=[(round(x0*UNITS),round(z0*UNITS)),(round(x1*UNITS),round(z0*UNITS)),
                  (round(x1*UNITS),round(z1*UNITS)),(round(x0*UNITS),round(z1*UNITS))]
        target_fill=polygons('difference',target_fill,[box_rect])

    rows,subjects,stock=ctx['rows'],ctx['subjects'],ctx['stock']
    nearest,height_at=ctx['nearest'],ctx['height_at']
    clipped=polygons('clip-mesh',subjects,target_fill)
    gap=polygons('difference',target_fill,stock)
    missing=polygons('triangulate',gap)

    def finish(v):
        x,z=v[0],v[2];grid_key=(round(x*UNITS),round(z*UNITS))
        v[1]=height_at(x,z,grid_key)
        v[0]-=tx;v[2]-=tz
        return tuple(v)

    per_mat=defaultdict(list);obj_by_mat={};count=0
    def add(obj,face):
        nonlocal count
        if signed_area([(v[0],v[2]) for v in face])>0:
            face.reverse()
        obj_by_mat[obj[12]]=obj
        per_mat[obj[12]].append(tuple(finish(v) for v in face))
        count+=1

    for piece in clipped:
        index=piece[0][0];obj,triangle=rows[index]
        add(obj,[interpolate((x/UNITS,z/UNITS),triangle) for x,z in piece[1:]])
    for piece in missing:
        p=(sum(x for x,z in piece)/3/UNITS,sum(z for x,z in piece)/3/UNITS)
        obj,triangle=nearest(p)
        face=[interpolate((x/UNITS,z/UNITS),triangle) for x,z in piece]
        add(obj,face)

    groups={}
    for mat_id,faces in per_mat.items():
        base_obj=obj_by_mat[mat_id]
        for chunk_idx in range(0,len(faces),18000):
            groups[(mat_id,chunk_idx//18000)]=(base_obj,faces[chunk_idx:chunk_idx+18000])

    walls,interior_floors=_chart_collision_faces_from_footprint(target_fill,tx,tz)

    original,g=ctx['original'],ctx['g']
    model=_patch_model_spatial_bsp(original,groups,collision_faces=[t for t in (walls+interior_floors) if _area_3d_sq(t)>=1e-8])
    textures={i:'RESOURCE\\Textures\\WorldMap\\geometry\\'+name for i,name in enumerate(g['textures'])}
    for name in textures.values():
        source(source_root,name+'.tx')
    model=metadata(model,texture_names=textures)
    root='RESOURCE/MODELS/SeamlessSeaChart/Mainland.gm'
    destination='RESOURCE/MODELS/SeamlessSeaChart/Mainland_inland.gm'
    identity=[1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.]
    files[root]=metadata(files[root],children=[('inland',identity)])
    files[destination]=model
    return {'source':{'path':ctx['path'],'sha256':sha(original)},'generator_sha256':sha(Path(__file__).read_bytes()),
            'polygon_tool_sha256':sha((ROOT/'tools/seamless_sea_chart.cpp').read_bytes()),
            'stock_triangles':g['header'][9],'retained_triangles':len(clipped),'connective_triangles':len(missing),
            'output_triangles':count,'collision_walls':len(walls),'collision_interior_triangles':len(interior_floors),
            'sea_closure_partition':has_sea_closure,'native_overlap_area_map_units':0,
            'native_coast_unchanged':True,'asset':destination}
