"""
Lustre TX: photoreal UI assets, rendered headless with Blender 4.5 (Cycles).

Run (from the repo root):
  "$BLENDER" -b --factory-startup --python Tools/ui/render_assets.py -- \
      --out Resources/ui [--only knobs|buttons|plate|leds|ledbuttons] [--preview]

Assets (everything is procedural, no external textures):
  OBLIQUE_K = 0.25: every raised part is sheared, y' = y + K*z (y = image up, z = height above the panel in Blender
        units), so the camera stays orthographic and straight down (top faces stay perfect circles) while a sliver of
        the side wall shows BELOW each raised top face (as if seen from slightly below the panel normal). Implemented as
        a shear matrix in matrix_parent_inverse of every mesh (object texture coordinates stay unsheared).
        A part whose top face is at height z has its face centre K*z BU = 100*K*z px ABOVE the unsheared centre.
  knob_{red,navy,cream,black}.png  512x512 RGBA. Anodized-aluminium knob cap, no pointer, cap height h = 0.55 R (99 px).
        The 360 px silhouette circle (outer edge of the chamfer, z = h - c) is centred on pixel (256,256) (the camera is
        shifted up by K*(h-c)); the flat top face (diameter 345.6 px) is then centred K*c = 1.8 px ABOVE (256,256), i.e. at
        y = 254.2. The side wall shows ~23 px below the face, the base sits lower; soft shadow to lower right.
  button_up.png / button_down.png  256x256 RGBA. Round hole (200 px, centred 128,128, hole stays centred: it is in the
        panel) in a black panel (top = shadow catcher, alpha only where the cap's shadow falls), natural-anodized silver
        cap (176 px) inside, with a dark gap. Up = cap top face 0.88 BU proud (face centre 22 px above image centre,
        y ~ 106), visible side wall below it, shadow to the lower right; down = cap top 0.09 BU proud (face ~2 px up),
        slightly darker.
  faceplate.png (.jpg if PNG > 3 MB)  2200x840 RGB. 19" rack panel, ears x 0-34 / 1066-1100 (editor units, 1 unit = 2 px),
        rack slots + screws, panel screws, powder-coat texture.
  contact_sheet.png                knobs + buttons on #141415 for review.
  led_panel_{red,green}_{off,on}.png          128x128 RGBA indicator LEDs (centre 64,64): domed frosted lens 40 px in a dark
        bezel of 52 px outer diameter; the panel itself is transparent. On = hot core + halo (alpha, to r = 62 px).
  led_button_{green,amber,red,blue,purple}_{off_up,off_down,on_down}.png  256x256: whole button is a lit lens (184 px
        face) in a thin dark bezel (200 px, centred 128,128), halo (on) to r = 126 px. Up = lens a cylinder whose face rim is
        0.92 BU proud (face centre 23 px above centre) with a frosted side wall below it; down = 0.09 BU proud (nearly
        flush, face ~2.25 px up). The lit lens's side wall glows too. (on_up is never shown, not rendered.)
  contact_sheet_ledbuttons.png     the lit buttons: rows off_up / off_down / on_down.
  contact_sheet_leds.png           the panel LEDs off / on, on #141415.

Conventions: orthographic camera looking down -Z (image right = +X, image up = +Y), 100 px per Blender unit
(1 BU = 10 mm), key light from the upper-left of the image (-X,+Y) at KEY_ELEV degrees elevation, so shadows fall to
the lower right. Standard view transform, 8-bit output.
"""
import bpy, bmesh, sys, os, math, time, struct, zlib, tempfile, argparse
import numpy as np
from mathutils import Vector, Matrix

# ----------------------------------------------------------------------------- constants
PPU = 100.0                 # pixels per Blender unit, all assets
OBLIQUE_K = 0.25            # oblique projection: y' = y + K*z (z = height above the panel, BU), all raised parts
KEY_ELEV = 52.0             # key light elevation (degrees); azimuth: from image upper-left
KEY_DIR = Vector((-1.0, 1.0, 0.0))

KNOB_FRAME = 512
KNOB_DIAM_PX = 360          # silhouette of the cap, centred at (256,256)
# red's lit face averages roughly #8c1a19 with the matte shading
KNOB_COLOURS = {'red': '#8a1a19', 'navy': '#1b2a52', 'cream': '#e6e1d3', 'black': '#1d1d1f'}

BTN_FRAME = 256
BTN_HOLE_PX = 200
BTN_CAP_PX = 176
BTN_SILVER = '#aeb1b5'
BTN_TOP_UP, BTN_TOP_DOWN = 0.88, 0.09     # cap top face height above the panel (BU)
LENS_TOP_UP, LENS_TOP_DOWN = 0.92, 0.09   # lit-button lens face rim height above the bezel (BU)

PLATE_W, PLATE_H = 2200, 840           # px; editor 1100 x 420 units, 1 unit = 2 px
EAR_W = 34                              # units
SLOT_W, SLOT_H = 14, 26                 # units
SLOTS = [(17, 52), (17, 368), (1083, 52), (1083, 368)]
RACK_SCREW_DIA, RACK_SCREW_DY = 13, 3   # units
PANEL_SCREWS = [(48, 22), (1052, 22), (48, 410), (1052, 410)]
PANEL_SCREW_DIA = 10


def srgb_to_lin(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def hex_lin(h, mult=1.0):
    h = h.lstrip('#')
    return tuple(srgb_to_lin(int(h[i:i + 2], 16) / 255.0) * mult for i in (0, 2, 4)) + (1.0,)


# ----------------------------------------------------------------------------- PNG io (no PIL available)
def png_read(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    pos, idat, w = 8, b'', 0
    while pos < len(data):
        ln, = struct.unpack('>I', data[pos:pos + 4]); typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]; pos += 12 + ln
        if typ == b'IHDR':
            w, h, bd, ct = struct.unpack('>IIBB', body[:10]); assert bd == 8 and ct in (2, 6) and body[12] == 0
        elif typ == b'IDAT':
            idat += body
    ch = 4 if ct == 6 else 3
    raw = np.frombuffer(zlib.decompress(idat), np.uint8)
    stride = w * ch
    out = np.zeros((h, stride), np.uint8)
    prev = np.zeros(stride, np.int32)
    for y in range(h):
        row = raw[y * (stride + 1):(y + 1) * (stride + 1)]
        f = row[0]; cur = row[1:].astype(np.int32)
        if f == 0:
            pass
        elif f == 2:
            cur = (cur + prev) & 255
        elif f == 1:
            for i in range(ch, stride):
                cur[i] = (cur[i] + cur[i - ch]) & 255
        elif f == 3:
            for i in range(stride):
                l = cur[i - ch] if i >= ch else 0
                cur[i] = (cur[i] + ((l + prev[i]) >> 1)) & 255
        elif f == 4:
            for i in range(stride):
                a = cur[i - ch] if i >= ch else 0; b = prev[i]; c = prev[i - ch] if i >= ch else 0
                p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                cur[i] = (cur[i] + pr) & 255
        out[y] = cur; prev = cur
    img = out.reshape(h, w, ch)
    if ch == 3:
        img = np.concatenate([img, np.full((h, w, 1), 255, np.uint8)], axis=2)
    return img


def png_write(path, img):
    h, w, ch = img.shape
    ct = 6 if ch == 4 else 2
    raw = b''.join(b'\x00' + img[y].tobytes() for y in range(h))
    def chunk(t, b):
        c = struct.pack('>I', len(b)) + t + b
        return c + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, ct, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


# ----------------------------------------------------------------------------- scene helpers
def new_scene(w, h, samples, transparent, ortho_w_bu, preview):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    cy = sc.cycles
    cy.device = 'CPU'
    try:
        prefs = bpy.context.preferences.addons['cycles'].preferences
        prefs.compute_device_type = 'METAL'
        prefs.get_devices()
        for d in prefs.devices:
            d.use = (d.type != 'CPU')
        if any(d.use for d in prefs.devices):
            cy.device = 'GPU'
    except Exception as e:
        print('GPU setup failed, using CPU:', e)
    cy.samples = samples
    cy.use_adaptive_sampling = True
    cy.adaptive_threshold = 0.004
    cy.use_denoising = True
    cy.denoiser = 'OPENIMAGEDENOISE'
    cy.denoising_input_passes = 'RGB_ALBEDO_NORMAL'
    cy.max_bounces = 8
    cy.sample_clamp_indirect = 4.0
    cy.sample_clamp_direct = 0.0
    sc.render.resolution_x, sc.render.resolution_y = w, h
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = transparent
    sc.render.filter_size = 1.2
    sc.view_settings.view_transform = 'Standard'
    sc.view_settings.look = 'None'
    sc.view_settings.exposure = 0.0
    sc.view_settings.gamma = 1.0
    sc.display_settings.display_device = 'sRGB'
    sc.render.dither_intensity = 0.0
    st = sc.render.image_settings
    st.file_format = 'PNG'; st.color_mode = 'RGBA' if transparent else 'RGB'; st.color_depth = '8'; st.compression = 15
    # camera: orthographic, straight down
    cam = bpy.data.cameras.new('cam'); cam.type = 'ORTHO'; cam.ortho_scale = ortho_w_bu
    cam.clip_start = 0.1; cam.clip_end = 100
    co = bpy.data.objects.new('cam', cam); co.location = (0, 0, 20); co.rotation_euler = (0, 0, 0)
    sc.collection.objects.link(co); sc.camera = co
    add_lights(sc)
    add_world(sc)
    return sc


def add_area(sc, name, direction, power, size, dist=30.0):
    d = Vector(direction).normalized()
    ld = bpy.data.lights.new(name, 'AREA'); ld.shape = 'SQUARE'; ld.size = size; ld.energy = power
    ob = bpy.data.objects.new(name, ld); ob.location = d * dist
    ob.rotation_euler = (-d).to_track_quat('-Z', 'Y').to_euler()
    sc.collection.objects.link(ob)


def add_lights(sc):
    e = math.radians(KEY_ELEV)
    k = KEY_DIR.normalized() * math.cos(e); k.z = math.sin(e)
    add_area(sc, 'key', k, 7000, 15)                       # large soft key: upper-left, 52 deg elevation
    f = Vector((0.9, -0.6, 0.0)).normalized() * math.cos(math.radians(40)); f.z = math.sin(math.radians(40))
    add_area(sc, 'fill', f, 450, 22)                       # weak fill, lower right
    rim = Vector((0.2, 0.9, 1.0))
    add_area(sc, 'top', rim, 300, 30)                      # faint top softbox for metal sheen


def add_world(sc):
    w = bpy.data.worlds.new('w'); w.use_nodes = True; sc.world = w
    nt = w.node_tree; nt.nodes.clear()
    tc = nt.nodes.new('ShaderNodeTexCoord')
    nrm = nt.nodes.new('ShaderNodeVectorMath'); nrm.operation = 'NORMALIZE'
    sep = nt.nodes.new('ShaderNodeSeparateXYZ')
    mr = nt.nodes.new('ShaderNodeMapRange'); mr.inputs['From Min'].default_value = -1; mr.inputs['From Max'].default_value = 1
    ramp = nt.nodes.new('ShaderNodeValToRGB')
    el = ramp.color_ramp.elements
    el[0].position = 0.0; el[0].color = (0.02, 0.02, 0.022, 1)
    el[1].position = 1.0; el[1].color = (0.6, 0.6, 0.62, 1)
    for p, c in ((0.5, 0.18), (0.62, 0.3), (0.8, 0.42)):
        e = el.new(p); e.color = (c, c, c * 1.02, 1)
    bg = nt.nodes.new('ShaderNodeBackground'); out = nt.nodes.new('ShaderNodeOutputWorld')
    L = nt.links.new
    L(tc.outputs['Generated'], nrm.inputs[0]); L(nrm.outputs[0], sep.inputs[0]); L(sep.outputs['Z'], mr.inputs['Value'])
    L(mr.outputs['Result'], ramp.inputs['Fac']); L(ramp.outputs['Color'], bg.inputs['Color']); L(bg.outputs[0], out.inputs[0])


def principled(nt):
    return nt.nodes.new('ShaderNodeBsdfPrincipled')


def new_mat(name):
    m = bpy.data.materials.new(name); m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        if n.type != 'OUTPUT_MATERIAL':
            nt.nodes.remove(n)
    return m, nt, nt.nodes['Material Output']


def alu_materials(hex_col, ring_period_px=2.6, top_rough=0.52, brighten=0.0, value_mult=1.0, side_metal=0.0, side_rough=0.7, side_dark=0.55, side_spec=0.12):
    """Returns [top, chamfer, side] anodized-aluminium materials."""
    base = hex_lin(hex_col, value_mult)
    # --- top: satin, anisotropic along circles, fine turning rings
    m, nt, out = new_mat('alu_top_' + hex_col)
    bsdf = principled(nt)
    bsdf.inputs['Base Color'].default_value = base
    bsdf.inputs['Metallic'].default_value = 1.0
    bsdf.inputs['Roughness'].default_value = top_rough
    bsdf.inputs['Anisotropic'].default_value = 0.12
    tc = nt.nodes.new('ShaderNodeTexCoord')
    # circular tangent = Z x position (object space -> world), so the sheen follows the turning rings
    cr = nt.nodes.new('ShaderNodeVectorMath'); cr.operation = 'CROSS_PRODUCT'
    cr.inputs[0].default_value = (0, 0, 1); nt.links.new(tc.outputs['Object'], cr.inputs[1])
    nz = nt.nodes.new('ShaderNodeVectorMath'); nz.operation = 'NORMALIZE'; nt.links.new(cr.outputs[0], nz.inputs[0])
    tw = nt.nodes.new('ShaderNodeVectorMath'); tw.operation = 'TRANSFORM_DIRECTION' if False else 'NORMALIZE'
    tx = nt.nodes.new('ShaderNodeVectorTransform'); tx.vector_type = 'VECTOR'; tx.convert_from = 'OBJECT'; tx.convert_to = 'WORLD'
    nt.links.new(nz.outputs[0], tx.inputs[0])
    class _T: pass
    tan = _T(); tan.outputs = {'Tangent': tx.outputs[0]}
    def wave(scale, phase):
        w = nt.nodes.new('ShaderNodeTexWave'); w.wave_type = 'RINGS'; w.rings_direction = 'Z'; w.wave_profile = 'SIN'
        w.inputs['Scale'].default_value = scale
        w.inputs['Distortion'].default_value = 0.5; w.inputs['Detail'].default_value = 2.0
        w.inputs['Detail Scale'].default_value = 4.0; w.inputs['Detail Roughness'].default_value = 0.6
        w.inputs['Phase Offset'].default_value = phase
        nt.links.new(tc.outputs['Object'], w.inputs['Vector']); return w
    # wave texture period = 2*pi/(20*scale) BU
    s1 = 2 * math.pi / (20 * (ring_period_px / PPU)); s2 = s1 * 1.37
    w1, w2 = wave(s1, 0.0), wave(s2, 1.7)
    add = nt.nodes.new('ShaderNodeMath'); add.operation = 'ADD'
    nt.links.new(w1.outputs['Fac'], add.inputs[0]); nt.links.new(w2.outputs['Fac'], add.inputs[1])
    bump = nt.nodes.new('ShaderNodeBump'); bump.inputs['Strength'].default_value = 0.07; bump.inputs['Distance'].default_value = 0.004
    nt.links.new(add.outputs[0], bump.inputs['Height'])
    # tiny roughness variation
    noi = nt.nodes.new('ShaderNodeTexNoise'); noi.inputs['Scale'].default_value = 25; noi.inputs['Detail'].default_value = 3
    nt.links.new(tc.outputs['Object'], noi.inputs['Vector'])
    mr = nt.nodes.new('ShaderNodeMapRange'); mr.inputs['To Min'].default_value = top_rough - 0.03; mr.inputs['To Max'].default_value = top_rough + 0.03
    nt.links.new(noi.outputs['Fac'], mr.inputs['Value']); nt.links.new(mr.outputs['Result'], bsdf.inputs['Roughness'])
    nt.links.new(bump.outputs['Normal'], bsdf.inputs['Normal']); nt.links.new(tan.outputs['Tangent'], bsdf.inputs['Tangent'])
    # gentle even-colour shading: brighter toward the upper-left, darker toward the lower-right (+-9 %)
    sp = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(tc.outputs['Object'], sp.inputs[0])
    df = nt.nodes.new('ShaderNodeMath'); df.operation = 'SUBTRACT'
    nt.links.new(sp.outputs['Y'], df.inputs[0]); nt.links.new(sp.outputs['X'], df.inputs[1])
    gr = nt.nodes.new('ShaderNodeMath'); gr.operation = 'MULTIPLY_ADD'
    gr.inputs[1].default_value = 0.09 / (1.8 * 1.414); gr.inputs[2].default_value = 1.0
    nt.links.new(df.outputs[0], gr.inputs[0])
    gcm = nt.nodes.new('ShaderNodeCombineColor')
    for k in ('Red', 'Green', 'Blue'):
        nt.links.new(gr.outputs[0], gcm.inputs[k])
    gmx = nt.nodes.new('ShaderNodeMix'); gmx.data_type = 'RGBA'; gmx.blend_type = 'MULTIPLY'; gmx.inputs['Factor'].default_value = 1.0
    gmx.inputs['A'].default_value = base; nt.links.new(gcm.outputs[0], gmx.inputs['B'])
    nt.links.new(gmx.outputs['Result'], bsdf.inputs['Base Color'])
    nt.links.new(bsdf.outputs[0], out.inputs[0])
    top = m
    # --- chamfer: polished, lighter and less saturated
    m, nt, out = new_mat('alu_chamfer_' + hex_col)
    b = principled(nt)
    lum = 0.3 * base[0] + 0.6 * base[1] + 0.1 * base[2]
    mix = 0.18
    b.inputs['Base Color'].default_value = tuple(min(1.0, (base[i] * (1 - mix) + lum * mix) * 1.9) for i in range(3)) + (1.0,)
    b.inputs['Metallic'].default_value = 1.0; b.inputs['Roughness'].default_value = 0.3
    nt.links.new(b.outputs[0], out.inputs[0]); chamfer = m
    # --- side
    m, nt, out = new_mat('alu_side_' + hex_col)
    b = principled(nt); b.inputs['Base Color'].default_value = tuple(c * side_dark for c in base[:3]) + (1.0,)   # wall: darker than the face
    b.inputs['Metallic'].default_value = side_metal; b.inputs['Roughness'].default_value = side_rough
    b.inputs['Specular IOR Level'].default_value = side_spec   # low: a grazing wall mustn't mirror the sky into grey
    nt.links.new(b.outputs[0], out.inputs[0]); side = m
    return [top, chamfer, side]


def paint_material(name, hex_col, rough=0.55, bump=0.12, gradient=None, spec=0.15, grain=0.0):
    m, nt, out = new_mat(name)
    b = principled(nt)
    b.inputs['Metallic'].default_value = 0.0; b.inputs['Roughness'].default_value = rough
    b.inputs['Specular IOR Level'].default_value = spec
    base = hex_lin(hex_col)
    if gradient:   # (x_bu_halfwidth, y_bu_halfheight, ampX, ampY)
        tc = nt.nodes.new('ShaderNodeTexCoord'); sep = nt.nodes.new('ShaderNodeSeparateXYZ')
        nt.links.new(tc.outputs['Object'], sep.inputs[0])
        hw, hh, ax, ay = gradient
        mx = nt.nodes.new('ShaderNodeMath'); mx.operation = 'MULTIPLY_ADD'
        mx.inputs[1].default_value = -ax / hw; mx.inputs[2].default_value = 1.0
        nt.links.new(sep.outputs['X'], mx.inputs[0])
        my = nt.nodes.new('ShaderNodeMath'); my.operation = 'MULTIPLY_ADD'
        my.inputs[1].default_value = ay / hh
        nt.links.new(sep.outputs['Y'], my.inputs[0]); nt.links.new(mx.outputs[0], my.inputs[2])
        mul = nt.nodes.new('ShaderNodeMix'); mul.data_type = 'RGBA'; mul.blend_type = 'MULTIPLY'; mul.inputs['Factor'].default_value = 1.0
        mul.inputs['A'].default_value = base
        nt.links.new(my.outputs[0], mul.inputs['B'])
        # B is a colour: feed the grey through a combine
        comb = nt.nodes.new('ShaderNodeCombineColor')
        for k in ('Red', 'Green', 'Blue'):
            nt.links.new(my.outputs[0], comb.inputs[k])
        nt.links.new(comb.outputs[0], mul.inputs['B'])
        colsock = mul.outputs['Result']
    else:
        colsock = None
        b.inputs['Base Color'].default_value = base
    # orange peel / powder coat: two non-repeating noises
    tc2 = nt.nodes.new('ShaderNodeTexCoord')
    n1 = nt.nodes.new('ShaderNodeTexNoise'); n1.inputs['Scale'].default_value = 38; n1.inputs['Detail'].default_value = 4; n1.inputs['Roughness'].default_value = 0.6
    n2 = nt.nodes.new('ShaderNodeTexNoise'); n2.inputs['Scale'].default_value = 190; n2.inputs['Detail'].default_value = 2; n2.inputs['Roughness'].default_value = 0.5
    nt.links.new(tc2.outputs['Object'], n1.inputs['Vector']); nt.links.new(tc2.outputs['Object'], n2.inputs['Vector'])
    mx2 = nt.nodes.new('ShaderNodeMath'); mx2.operation = 'ADD'
    nt.links.new(n1.outputs['Fac'], mx2.inputs[0]); nt.links.new(n2.outputs['Fac'], mx2.inputs[1])
    bp = nt.nodes.new('ShaderNodeBump'); bp.inputs['Strength'].default_value = bump * 1.0; bp.inputs['Distance'].default_value = 0.02
    nt.links.new(mx2.outputs[0], bp.inputs['Height']); nt.links.new(bp.outputs['Normal'], b.inputs['Normal'])
    # powder-coat grain also modulates albedo a little (what makes orange peel readable from straight above)
    mr = nt.nodes.new('ShaderNodeMapRange'); mr.inputs['From Min'].default_value = 0.85; mr.inputs['From Max'].default_value = 1.15
    mr.inputs['To Min'].default_value = 1.0 - grain; mr.inputs['To Max'].default_value = 1.0 + grain
    nt.links.new(mx2.outputs[0], mr.inputs['Value'])
    gc = nt.nodes.new('ShaderNodeCombineColor')
    for k in ('Red', 'Green', 'Blue'):
        nt.links.new(mr.outputs['Result'], gc.inputs[k])
    gm = nt.nodes.new('ShaderNodeMix'); gm.data_type = 'RGBA'; gm.blend_type = 'MULTIPLY'; gm.inputs['Factor'].default_value = 1.0
    if colsock is not None:
        nt.links.new(colsock, gm.inputs['A'])
    else:
        gm.inputs['A'].default_value = base
    nt.links.new(gc.outputs[0], gm.inputs['B']); nt.links.new(gm.outputs['Result'], b.inputs['Base Color'])
    nt.links.new(b.outputs[0], out.inputs[0])
    return m


def holdout_material():
    m, nt, out = new_mat('holdout'); h = nt.nodes.new('ShaderNodeHoldout'); nt.links.new(h.outputs[0], out.inputs[0]); return m


def emission_material(col=(1, 1, 1, 1)):
    m, nt, out = new_mat('emit'); e = nt.nodes.new('ShaderNodeEmission'); e.inputs['Color'].default_value = col
    nt.links.new(e.outputs[0], out.inputs[0]); return m


def flat_mat(name, lin, rough=0.8):
    m, nt, out = new_mat(name); b = principled(nt); b.inputs['Base Color'].default_value = (lin, lin, lin, 1)
    b.inputs['Roughness'].default_value = rough; b.inputs['Specular IOR Level'].default_value = 0.0
    nt.links.new(b.outputs[0], out.inputs[0]); return m


def metal_mat(name, lin, rough, metallic=1.0):
    m, nt, out = new_mat(name); b = principled(nt); b.inputs['Base Color'].default_value = (lin[0], lin[1], lin[2], 1)
    b.inputs['Metallic'].default_value = metallic; b.inputs['Roughness'].default_value = rough
    nt.links.new(b.outputs[0], out.inputs[0]); return m


# ----------------------------------------------------------------------------- geometry
def lathe(name, profile, mat_ids, nseg=360, sharp_rings=True, smooth_rings=()):
    """Solid of revolution about Z. profile = [(r,z),...] from the axis outward / downward; mat_ids[i] for segment i->i+1."""
    verts, ring = [], []
    rings = []
    for (r, z) in profile:
        if r < 1e-9:
            rings.append([len(verts)]); verts.append((0.0, 0.0, z))
        else:
            idx = []
            for j in range(nseg):
                a = 2 * math.pi * j / nseg; idx.append(len(verts)); verts.append((r * math.cos(a), r * math.sin(a), z))
            rings.append(idx)
    faces, fm = [], []
    for i in range(len(profile) - 1):
        A, B = rings[i], rings[i + 1]
        for j in range(nseg):
            j1 = (j + 1) % nseg
            if len(A) == 1:
                faces.append((A[0], B[j], B[j1]))
            else:
                faces.append((A[j], B[j], B[j1], A[j1]))
            fm.append(mat_ids[i])
    me = bpy.data.meshes.new(name); me.from_pydata(verts, [], faces)
    me.update()
    me.polygons.foreach_set('use_smooth', [True] * len(me.polygons))
    me.polygons.foreach_set('material_index', fm)
    if sharp_rings:
        ringof = {}
        for ri, idx in enumerate(rings):
            for v in idx:
                ringof[v] = ri
        for e in me.edges:
            a, b = e.vertices
            if ringof[a] == ringof[b] and len(rings[ringof[a]]) > 1 and ringof[a] not in smooth_rings:
                e.use_edge_sharp = True
    me.update()
    return me


def link(sc, name, me, loc=(0, 0, 0), mats=()):
    ob = bpy.data.objects.new(name, me); ob.location = loc
    for m in mats:
        me.materials.append(m)
    sc.collection.objects.link(ob)
    return ob


def knob_cap_mesh(name, R, h, c):
    # chamfer = short polished arc (4 facets, tilt 18..72 deg, smooth-shaded) so it catches a highlight
    prof = [(0, h), (R - c, h)]
    tilts = [0, 18, 36, 54, 72, 90]
    cx, cz = R - c, h - c * 0.0
    # quarter-ish arc from the top edge (R-c,h) to the side (R,h-c): circle centred (R-c, h-c) radius c
    mid = [(R - c + c * math.sin(math.radians(t)), h - c + c * math.cos(math.radians(t))) for t in (18, 36, 54, 72)]
    prof += mid + [(R, h - c), (R, 0)]
    # segments: 0 top, 1..5 chamfer (6 points between), then side
    ids = [0] + [1] * 5 + [2]
    return lathe(name, prof, ids, smooth_rings=set(range(2, 6)))


def box_mesh(name, x0, x1, y0, y1, z0, z1):
    v = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    f = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    me = bpy.data.meshes.new(name); me.from_pydata(v, [], f); me.update(); return me


def prism_mesh(name, poly, z0, z1):
    bm = bmesh.new()
    vs = [bm.verts.new((x, y, z0)) for x, y in poly]
    fc = bm.faces.new(vs)
    r = bmesh.ops.extrude_face_region(bm, geom=[fc])
    for ve in [e for e in r['geom'] if isinstance(e, bmesh.types.BMVert)]:
        ve.co.z = z1
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free(); return me


def stadium_poly(w, h, n=24):
    r = w / 2; ly = h / 2 - r
    pts = []
    for i in range(n + 1):
        a = math.pi * i / n; pts.append((r * math.cos(a), ly + r * math.sin(a)))
    for i in range(n + 1):
        a = math.pi + math.pi * i / n; pts.append((r * math.cos(a), -ly + r * math.sin(a)))
    return pts


def screw_head_mesh(sc, name, dia, mat):
    """Pan-head cross-recess (Phillips) screw head, base at z=0, built then cross cut with a boolean and baked."""
    R = dia / 2; H = 0.42 * dia; zw = 0.22 * H; n = 2.6
    prof = [(0, H)]
    for k in range(1, 22):
        t = k / 21.0
        prof.append((R * t, zw + (H - zw) * (1 - t ** n) ** (1 / n)))
    prof.append((R, 0.0)) if prof[-1][0] < R - 1e-9 else None
    prof.append((R * 0.999, 0.0)) if False else None
    me = lathe(name, prof, [0] * (len(prof) - 1), nseg=48, sharp_rings=False)
    ob = link(sc, name, me, mats=[mat])
    cut = bpy.data.collections.new('cross_' + name); sc.collection.children.link(cut)
    L = 0.64 * dia; W = 0.15 * dia
    for i, (sx, sy) in enumerate(((L, W), (W, L))):
        bm = box_mesh('c%d' % i, -sx / 2, sx / 2, -sy / 2, sy / 2, H * 0.5, H + 0.1)
        co = bpy.data.objects.new('c%d' % i, bm); cut.objects.link(co); co.hide_render = True
    md = ob.modifiers.new('cross', 'BOOLEAN'); md.operation = 'DIFFERENCE'; md.operand_type = 'COLLECTION'
    md.collection = cut; md.solver = 'EXACT'
    dg = bpy.context.evaluated_depsgraph_get()
    baked = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
    for o in list(cut.objects):
        bpy.data.objects.remove(o)
    bpy.data.collections.remove(cut)
    bpy.data.objects.remove(ob)
    baked.name = name + '_baked'
    return baked


# ----------------------------------------------------------------------------- render
def render_to(sc, path):
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)


def shear_scene(sc):
    """Oblique projection: world y' = y + OBLIQUE_K*z for every mesh (parent-inverse shear, so Object texture coordinates
    and the materials built on them stay unsheared; lights and camera are untouched)."""
    em = bpy.data.objects.new('shear', None); sc.collection.objects.link(em)
    S = Matrix.Identity(4); S[1][2] = OBLIQUE_K
    for ob in list(sc.objects):
        if ob.type == 'MESH':
            ob.parent = em; ob.matrix_parent_inverse = S


def setup_mask(sc, face=None):
    """Geometry-check variant: caps = white emission, everything else holdout / hidden. face = set of material slots of the
    caps that stay emissive (the others become holdout), e.g. {0} = flat top only."""
    for ob in sc.objects:
        if ob.type != 'MESH':
            continue
        if ob.get('cap'):
            for i in range(len(ob.data.materials)):
                ob.data.materials[i] = emission_material() if (face is None or i in face) else holdout_material()
        elif ob.get('catcher'):
            ob.hide_render = True
        else:
            for i in range(len(ob.data.materials)):
                ob.data.materials[i] = holdout_material()
    sc.cycles.use_denoising = False; sc.cycles.samples = 32
    sc.world = bpy.data.worlds.new('black'); sc.world.use_nodes = True
    sc.world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.0


def measure_mask(img):
    a = img[..., 3].astype(np.float64) / 255.0
    ys, xs = np.nonzero(a > 0.5)
    h, w = a.shape
    # sub-pixel edge: use coverage-sum per row/col through the centre row
    row = a[h // 2].sum(); col = a[:, w // 2].sum()
    yy, xx = np.mgrid[0:h, 0:w]
    cx = (a * (xx + 0.5)).sum() / a.sum(); cy = (a * (yy + 0.5)).sum() / a.sum()
    eqd = 2 * math.sqrt(a.sum() / math.pi)
    return dict(width_row=row, height_col=col, centroid=(cx, cy), eq_diam=eqd, bbox=(xs.min(), xs.max() + 1, ys.min(), ys.max() + 1))


def mask_variants(build, frame, variants, tmp, tag):
    """Render emission masks of build(sc) for each (name, face-slot-set) and measure them."""
    out = {}
    for vname, face in variants:
        sc = new_scene(frame, frame, 32, True, frame / PPU, False)
        build(sc); setup_mask(sc, face)
        p = os.path.join(tmp, 'mask_%s_%s.png' % (tag, vname)); render_to(sc, p)
        out[vname] = measure_mask(png_read(p))
    return out


def log_masks(report, label, frame, ms, ss=1):
    for vname, m in ms.items():
        report.setdefault('masks', []).append((label + ' ' + vname, frame, m, ss))


# ----------------------------------------------------------------------------- assets
def build_knob(sc, hexcol, shadow=True):
    R = KNOB_DIAM_PX / 2 / PPU; h = 0.55 * R; c = 0.04 * R
    me = knob_cap_mesh('knob', R, h, c)
    ob = link(sc, 'knob', me, mats=alu_materials(hexcol)); ob['cap'] = True
    if shadow:
        pl = bpy.data.meshes.new('catcher'); pl.from_pydata([(-6, -6, -0.002), (6, -6, -0.002), (6, 6, -0.002), (-6, 6, -0.002)], [], [(0, 1, 2, 3)])
        pl.materials.append(flat_mat('catcher_paint', 0.012, 0.6))   # the panel is matte black: bounce/reflect like it
        po = bpy.data.objects.new('catcher', pl); po.is_shadow_catcher = True; po['catcher'] = True
        sc.collection.objects.link(po)
    shear_scene(sc)
    # centre the 360 px silhouette circle (outer chamfer edge, z = h - c) at the image centre
    sc.camera.location.y = OBLIQUE_K * (h - c)
    return ob


def fade_edges(img, margin=48):
    h, w = img.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w]
    d = np.minimum(np.minimum(xx, w - 1 - xx), np.minimum(yy, h - 1 - yy)).astype(np.float64)
    t = np.clip(d / margin, 0, 1); f = t * t * (3 - 2 * t)
    out = img.copy(); out[..., 3] = np.round(img[..., 3] * f).astype(np.uint8)
    return out


def do_knobs(args, tmp, report):
    samples = 24 if args.preview else 320
    outdir = os.path.join(args.out, '_preview') if args.preview else args.out
    os.makedirs(outdir, exist_ok=True)
    for name, hexcol in KNOB_COLOURS.items():
        sc = new_scene(KNOB_FRAME, KNOB_FRAME, samples, True, KNOB_FRAME / PPU, args.preview)
        build_knob(sc, hexcol)
        p = os.path.join(tmp, 'knob_%s.png' % name); render_to(sc, p)
        img = fade_edges(png_read(p))
        png_write(os.path.join(outdir, 'knob_%s.png' % name), img)
    if not args.preview:
        log_masks(report, 'knob', KNOB_FRAME, mask_variants(lambda s: build_knob(s, '#ffffff', shadow=False), KNOB_FRAME,
                  [('flat top', {0}), ('top+chamfer (360 px outline)', {0, 1}), ('whole cap incl. side', None)], tmp, 'knob'))


def build_button(sc, down):
    Rh = BTN_HOLE_PX / 2 / PPU; Rc = BTN_CAP_PX / 2 / PPU
    cham = 0.03                                   # hole-edge chamfer, inside the 200 px outer diameter
    thick = 0.45
    # panel: ring from the hole to beyond the frame corner; top surface = holdout, chamfer + wall = black paint
    prof = [(Rh, 0.0), (Rh - cham, -cham), (Rh - cham, -thick)]
    me = lathe('panel', prof, [0, 0], nseg=360)
    paint = paint_material('panel_paint', '#151516', rough=0.55, bump=0.05)
    pob = link(sc, 'panel', me, mats=[paint])
    # panel top surface: shadow catcher (alpha only where the cap's shadow falls), also hides the sheared hole floor
    cat = lathe('catcher', [(Rh, 0.0), (1.95, 0.0)], [0], nseg=360)
    co = link(sc, 'catcher', cat, mats=[holdout_material()]); co.is_shadow_catcher = True; co['catcher'] = True
    # floor of the hole
    fl = lathe('floor', [(0, -thick), (1.4, -thick)], [0], nseg=96)
    link(sc, 'floor', fl, mats=[flat_mat('floor', 0.05 if not down else 0.012, 0.7)])
    # cap
    top = BTN_TOP_DOWN if down else BTN_TOP_UP      # flat top face height above the panel
    h = top + 0.40                                  # shaft ends 0.40 below the panel, above the hole floor
    cm = knob_cap_mesh('cap', Rc, h, 0.04)
    ob = link(sc, 'cap', cm, loc=(0, 0, top - h), mats=alu_materials(BTN_SILVER, ring_period_px=2.4, top_rough=0.5, value_mult=0.7 if down else 1.0,
                                                              side_metal=0.25, side_rough=0.6))
    ob['cap'] = True
    shear_scene(sc)


def do_buttons(args, tmp, report):
    samples = 24 if args.preview else 400
    outdir = os.path.join(args.out, '_preview') if args.preview else args.out
    os.makedirs(outdir, exist_ok=True)
    for down in (False, True):
        nm = 'button_down' if down else 'button_up'
        sc = new_scene(BTN_FRAME, BTN_FRAME, samples, True, BTN_FRAME / PPU, args.preview)
        build_button(sc, down)
        p = os.path.join(tmp, nm + '.png'); render_to(sc, p)
        png_write(os.path.join(outdir, nm + '.png'), png_read(p))
        if not args.preview:
            report[nm] = png_read(p)
    if not args.preview:
        for down in (False, True):
            log_masks(report, 'button_down' if down else 'button_up', BTN_FRAME,
                      mask_variants(lambda s: build_button(s, down), BTN_FRAME,
                                    [('flat top', {0}), ('top+chamfer (176 px outline)', {0, 1}), ('whole cap incl. side', None)], tmp, 'btn%d' % down))


def u2b(ux, uy):
    """editor units (origin top-left, y down) -> Blender units."""
    return ((ux * 2 - PLATE_W / 2) / PPU, (PLATE_H / 2 - uy * 2) / PPU)


def do_plate(args, tmp, report):
    f = 0.5 if args.preview else 1.0
    W, H = int(PLATE_W * f), int(PLATE_H * f)
    samples = 24 if args.preview else 256
    sc = new_scene(W, H, samples, False, PLATE_W / PPU, args.preview)
    outdir = os.path.join(args.out, '_preview') if args.preview else args.out
    os.makedirs(outdir, exist_ok=True)
    hw, hh = PLATE_W / PPU / 2, PLATE_H / PPU / 2
    t = 0.3                                                    # panel thickness
    paint = paint_material('powder', '#161617', rough=0.42, bump=1.0, gradient=(hw, hh, 0.14, 0.20), spec=0.10, grain=0.30)
    gap = 0.012
    ex0, ex1 = u2b(EAR_W, 0)[0], u2b(1100 - EAR_W, 0)[0]
    # slots cut in the ears (stadium cutters in a collection, boolean difference)
    cut = bpy.data.collections.new('slots'); sc.collection.children.link(cut)
    for (ux, uy) in SLOTS:
        x, y = u2b(ux, uy)
        pm = prism_mesh('slot', stadium_poly(SLOT_W * 2 / PPU, SLOT_H * 2 / PPU), -t - 0.5, 0.5)
        co = bpy.data.objects.new('slot', pm); co.location = (x, y, 0); cut.objects.link(co); co.hide_render = True
    def plate(name, x0, x1, slots):
        me = box_mesh(name, x0, x1, -hh, hh, -t, 0.0)
        ob = link(sc, name, me, mats=[paint])
        if slots:
            md = ob.modifiers.new('slots', 'BOOLEAN'); md.operation = 'DIFFERENCE'; md.operand_type = 'COLLECTION'
            md.collection = cut; md.solver = 'EXACT'
        bv = ob.modifiers.new('bevel', 'BEVEL'); bv.width = 0.022; bv.segments = 2; bv.limit_method = 'ANGLE'; bv.angle_limit = math.radians(35)
        return ob
    plate('ear_l', -hw, ex0 - gap / 2, True)
    plate('ear_r', ex1 + gap / 2, hw, True)
    plate('face', ex0 + gap / 2, ex1 - gap / 2, False)
    # black cavity behind (what is seen through the slots and the seams)
    pl = bpy.data.meshes.new('floor'); pl.from_pydata([(-14, -8, -1.2), (14, -8, -1.2), (14, 8, -1.2), (-14, 8, -1.2)], [], [(0, 1, 2, 3)])
    link(sc, 'floor', pl, mats=[flat_mat('cavity', 0.0015)])
    # screws
    black = metal_mat('blackoxide', (0.16, 0.16, 0.17), 0.26, 0.85)
    steel = metal_mat('steel', (0.20, 0.21, 0.22), 0.34, 1.0)
    rk = screw_head_mesh(sc, 'rack', RACK_SCREW_DIA * 2 / PPU, black)
    ps = screw_head_mesh(sc, 'pan', PANEL_SCREW_DIA * 2 / PPU, steel)
    for (ux, uy) in SLOTS:
        x, y = u2b(ux, uy + RACK_SCREW_DY)
        link(sc, 'rackscrew', rk, loc=(x, y, 0.0))
    for (ux, uy) in PANEL_SCREWS:
        x, y = u2b(ux, uy)
        link(sc, 'panelscrew', ps, loc=(x, y, 0.0))
    p = os.path.join(tmp, 'faceplate.png'); render_to(sc, p)
    png_p = os.path.join(outdir, 'faceplate.png')
    import shutil
    shutil.copy(p, png_p)
    size = os.path.getsize(png_p)
    if size > 3 * 1024 * 1024 and not args.preview:
        img = bpy.data.images['Render Result']
        sc.render.image_settings.file_format = 'JPEG'; sc.render.image_settings.quality = 92
        jp = os.path.join(outdir, 'faceplate.jpg'); img.save_render(jp, scene=sc)
        os.remove(png_p); report['plate_file'] = jp
    else:
        report['plate_file'] = png_p


def do_sheet(args, report):
    names = ['knob_red', 'knob_navy', 'knob_cream', 'knob_black']
    bg = np.array([0x14, 0x14, 0x15], np.float64)
    sheet = np.zeros((512 + 256 + 3 * 24, 4 * 512, 3), np.float64); sheet[:] = bg
    def put(img, x, y):
        a = img[..., 3:4].astype(np.float64) / 255.0
        h, w = img.shape[:2]
        sheet[y:y + h, x:x + w] = img[..., :3] * a + sheet[y:y + h, x:x + w] * (1 - a)
    for i, n in enumerate(names):
        put(png_read(os.path.join(args.out, n + '.png')), i * 512, 0)
    put(png_read(os.path.join(args.out, 'button_up.png')), 128, 512 + 24)
    put(png_read(os.path.join(args.out, 'button_down.png')), 128 + 512, 512 + 24)
    png_write(os.path.join(args.out, 'contact_sheet.png'), np.round(sheet).astype(np.uint8))


# ----------------------------------------------------------------------------- indicator LEDs
LED_SS = 4                                   # supersampling of the Cycles render (box-filtered down afterwards)
LED_PANEL = dict(frame=128, lens=40, ring=52, halo=62, peak=0.55, prefix='led_panel_')
LED_BUTTON = dict(frame=256, lens=184, ring=200, halo=126, peak=0.50, prefix='led_button_', dome=0.14, chamfer=0.025,
                  mat=dict(wmix=0.55, wpow=3.0, sgain=1.0, base_mul=0.3), oblique=True,
                  states=(('off_up', False, True), ('off_down', False, False), ('on_down', True, False)))
LED_PANEL_COLOURS = {'red': '#ff3b2f', 'green': '#3ee05a'}
LED_BUTTON_COLOURS = {'green': '#3ee05a', 'amber': '#ffa21f', 'red': '#ff3b2f', 'blue': '#3a7bff', 'purple': '#a04dff'}


def lens_material(hexcol, on, R, wmix=0.88, wpow=2.2, sgain=2.6, base_mul=0.3):
    col = hex_lin(hexcol)
    m, nt, out = new_mat('lens_%s_%d' % (hexcol, on))
    b = principled(nt)
    b.inputs['Roughness'].default_value = 0.36
    b.inputs['Specular IOR Level'].default_value = 0.6
    b.inputs['IOR'].default_value = 1.5
    N = nt.nodes.new; L = nt.links.new
    tc = N('ShaderNodeTexCoord'); sp = N('ShaderNodeSeparateXYZ'); cb = N('ShaderNodeCombineXYZ')
    L(tc.outputs['Object'], sp.inputs[0]); L(sp.outputs['X'], cb.inputs['X']); L(sp.outputs['Y'], cb.inputs['Y'])
    ln = N('ShaderNodeVectorMath'); ln.operation = 'LENGTH'; L(cb.outputs[0], ln.inputs[0])
    rho = N('ShaderNodeMath'); rho.operation = 'DIVIDE'; rho.use_clamp = True
    L(ln.outputs['Value'], rho.inputs[0]); rho.inputs[1].default_value = R          # 0 centre .. 1 lens edge
    inv = N('ShaderNodeMath'); inv.operation = 'SUBTRACT'; inv.inputs[0].default_value = 1.0
    L(rho.outputs[0], inv.inputs[1])
    mx = N('ShaderNodeMix'); mx.data_type = 'RGBA'
    if on:
        pw = N('ShaderNodeMath'); pw.operation = 'POWER'; L(inv.outputs[0], pw.inputs[0]); pw.inputs[1].default_value = wpow
        wm = N('ShaderNodeMath'); wm.operation = 'MULTIPLY'; L(pw.outputs[0], wm.inputs[0]); wm.inputs[1].default_value = wmix
        L(wm.outputs[0], mx.inputs['Factor'])
        mx.inputs['A'].default_value = col; mx.inputs['B'].default_value = (1, 1, 1, 1)
        L(mx.outputs['Result'], b.inputs['Emission Color'])
        p2 = N('ShaderNodeMath'); p2.operation = 'POWER'; L(inv.outputs[0], p2.inputs[0]); p2.inputs[1].default_value = 2.0
        st = N('ShaderNodeMath'); st.operation = 'MULTIPLY_ADD'; L(p2.outputs[0], st.inputs[0])
        st.inputs[1].default_value = sgain; st.inputs[2].default_value = 0.92
        L(st.outputs[0], b.inputs['Emission Strength'])
        b.inputs['Base Color'].default_value = tuple(c * base_mul for c in col[:3]) + (1.0,)
    else:
        # dark tinted plastic, a little lighter toward the rim (thicker lens wall), faint internal sheen
        L(rho.outputs[0], mx.inputs['Factor'])
        mx.inputs['A'].default_value = tuple(c * 0.05 for c in col[:3]) + (1.0,)
        mx.inputs['B'].default_value = tuple(c * 0.16 for c in col[:3]) + (1.0,)
        L(mx.outputs['Result'], b.inputs['Base Color'])
        b.inputs['Emission Color'].default_value = col; b.inputs['Emission Strength'].default_value = 0.025
    L(b.outputs[0], out.inputs[0])
    return m


def build_led(sc, spec, hexcol, on, up=False):
    lens_px, ring_px = spec['lens'], spec['ring']
    R = lens_px / 2 / PPU; Rr = ring_px / 2 / PPU
    hd = spec.get('dome', 0.45) * R; Rs = (R * R + hd * hd) / (2 * hd)
    phimax = math.asin(R / Rs); n = 24
    prof = [(Rs * math.sin(phimax * i / n), Rs * math.cos(phimax * i / n) - (Rs - hd)) for i in range(n)]
    prof += [(R, 0.0), (R, -0.03)]
    obl = spec.get('oblique')
    zr = (LENS_TOP_UP if up else LENS_TOP_DOWN) if obl else 0.0     # height of the lens face rim above the bezel
    prof = [(r, z + zr) for (r, z) in prof[:-1]] + [prof[-1]]
    # slot 0 = dome face, slot 1 = side wall (same material); the dome/wall edge is sharp
    n_d = len(prof) - 2
    lens = lathe('lens', prof, [0] * n_d + [1], nseg=360, smooth_rings=set(range(n_d)))
    lm = lens_material(hexcol, on, R, **spec.get('mat', {}))
    lo = link(sc, 'lens', lens, mats=[lm, lm]); lo['lens'] = True
    ch = spec.get('chamfer', 0.012)
    bd = (ch + 0.002) if obl else 0.15                       # bezel is a thin ring AT the panel: no deep wall to shear into view
    bp = [(0, -0.03), (0.9 * R, -0.03), (0.9 * R, 0.0), (Rr - ch, 0.0), (Rr, -ch), (Rr, -bd)]
    bz = lathe('bezel', bp, [0] * (len(bp) - 1), nseg=360)
    bm = paint_material('bezel', '#0b0b0c', rough=0.42, bump=0.0, spec=0.35)
    bo = link(sc, 'bezel', bz, mats=[bm]); bo['bezel'] = True
    add_area(sc, 'spec', (-0.45, 0.45, 0.78), 150, 2.0)       # small softbox: the little highlight on the dome
    if obl:
        shear_scene(sc)


def led_scene(spec, hexcol, on, samples, ss, up=False):
    px = spec['frame'] * ss
    sc = new_scene(px, px, samples, True, spec['frame'] / PPU, False)
    build_led(sc, spec, hexcol, on, up)
    return sc


def led_mask(spec, tmp, which, ss, up=False):
    """which: 'lens' (dome + wall), 'face' (dome only) or 'all' (lens + bezel)."""
    sc = led_scene(spec, '#ffffff', False, 32, ss, up)
    for ob in sc.objects:
        if ob.type == 'MESH':
            ob['cap'] = bool(ob.get('lens')) or (which == 'all' and bool(ob.get('bezel')))
    setup_mask(sc, {0} if which == 'face' else None)
    p = os.path.join(tmp, 'ledmask_%s_%s_%d.png' % (spec['prefix'], which, up)); render_to(sc, p)
    return png_read(p)


def box_down(a, ss):
    h, w = a.shape[:2]
    return a.reshape(h // ss, ss, w // ss, ss, -1).mean(axis=(1, 3))


def led_finish(spec, rgba_ss, mask_ss, hexcol, on, ss):
    """Supersampled render + canonical alpha -> final straight-alpha PNG array with halo (on only)."""
    F = spec['frame']; c = F / 2.0
    rgb = rgba_ss[..., :3].astype(np.float64) / 255.0
    a_ss = mask_ss[..., 3].astype(np.float64) / 255.0               # same geometry mask for off and on
    pre = box_down(np.dstack([rgb * a_ss[..., None], a_ss]), ss)
    a = pre[..., 3]; prergb = pre[..., :3]
    yy, xx = np.mgrid[0:F, 0:F]
    r = np.hypot(xx + 0.5 - c, yy + 0.5 - c)
    col = np.array([srgb_to_lin_inv(hex_lin(hexcol)[i]) for i in range(3)])
    Rl, Rr = spec['lens'] / 2.0, spec['ring'] / 2.0
    if on:
        # light spilling a little onto the dark bezel (alpha unchanged)
        spill = 0.10 * np.exp(-np.maximum(r - Rl, 0) / 3.0) * (r > Rl - 1.0) * a
        prergb = prergb + col[None, None, :] * spill[..., None]
        d = np.clip((r - Rr) / (spec['halo'] - Rr), 0, 1)
        g = (0.65 * np.exp(-4.0 * d) + 0.35 * (1 - d)) * (1 - d) ** 2
        ha = spec['peak'] * g
        prergb = prergb + col[None, None, :] * (ha * (1 - a))[..., None]
        a = a + ha * (1 - a)
    rng = np.random.default_rng(7)
    a8 = np.floor(np.clip(a, 0, 1) * 255.0 + rng.random(a.shape)) / 255.0   # unbiased dither: no banding in the halo
    a8 = np.where(a >= 0.999, 1.0, a8)
    straight = np.where(a[..., None] > 1e-6, prergb / np.maximum(a[..., None], 1e-6), col[None, None, :])
    out = np.dstack([np.clip(straight, 0, 1) * 255.0, a8 * 255.0])
    return np.round(out).astype(np.uint8)


def srgb_to_lin_inv(l):
    return 12.92 * l if l <= 0.0031308 else 1.055 * l ** (1 / 2.4) - 0.055


LED_GROUPS = (('panel', LED_PANEL, LED_PANEL_COLOURS),)
LED_BTN_GROUPS = (('button', LED_BUTTON, LED_BUTTON_COLOURS),)


def led_states(spec):
    return spec.get('states') or (('off', False, False), ('on', True, False))


def do_leds(args, tmp, report, groups=None):
    samples = 24 if args.preview else 256
    ss = 2 if args.preview else LED_SS
    outdir = os.path.join(args.out, '_preview') if args.preview else args.out
    os.makedirs(outdir, exist_ok=True)
    for key, spec, cols in (groups or LED_GROUPS):
        masks = {}
        for up in sorted({u for (_, _, u) in led_states(spec)}):
            masks[up] = led_mask(spec, tmp, 'all', ss, up)
            report['led_%s_lens_mask_%d' % (key, up)] = measure_mask(led_mask(spec, tmp, 'lens', ss, up))
            report['led_%s_all_mask_%d' % (key, up)] = measure_mask(masks[up])
            if spec.get('oblique'):
                report['led_%s_face_mask_%d' % (key, up)] = measure_mask(led_mask(spec, tmp, 'face', ss, up))
        for name, hexcol in cols.items():
            for (suffix, on, up) in led_states(spec):
                sc = led_scene(spec, hexcol, on, samples, ss, up)
                nm = '%s%s_%s.png' % (spec['prefix'], name, suffix)
                p = os.path.join(tmp, nm); render_to(sc, p)
                png_write(os.path.join(outdir, nm), led_finish(spec, png_read(p), masks[up], hexcol, on, ss))


def resize_bilinear(a, nh, nw):
    h, w = a.shape[:2]
    ys = np.clip((np.arange(nh) + 0.5) * h / nh - 0.5, 0, h - 1); xs = np.clip((np.arange(nw) + 0.5) * w / nw - 0.5, 0, w - 1)
    y0 = np.floor(ys).astype(int); y1 = np.minimum(y0 + 1, h - 1); fy = (ys - y0)[:, None, None]
    x0 = np.floor(xs).astype(int); x1 = np.minimum(x0 + 1, w - 1); fx = (xs - x0)[None, :, None]
    t = a[y0][:, x0] * (1 - fx) + a[y0][:, x1] * fx
    b = a[y1][:, x0] * (1 - fx) + a[y1][:, x1] * fx
    return t * (1 - fy) + b * fy


def over(base, img, scale, cx, cy):
    """Composite straight-alpha uint8 RGBA img (scaled bilinearly, premultiplied) centred at (cx, cy) onto float RGB base."""
    f = img.astype(np.float64) / 255.0
    pre = np.dstack([f[..., :3] * f[..., 3:4], f[..., 3:4]])
    nh = int(round(img.shape[0] * scale)); nw = int(round(img.shape[1] * scale))
    pre = resize_bilinear(pre, nh, nw)
    y0 = int(round(cy - nh / 2)); x0 = int(round(cx - nw / 2))
    base[y0:y0 + nh, x0:x0 + nw] = pre[..., :3] * 255.0 + base[y0:y0 + nh, x0:x0 + nw] * (1 - pre[..., 3:4])


def do_leds_sheet(args):
    bg = np.array([0x14, 0x14, 0x15], np.float64)
    T = 256
    sheet = np.zeros((T, T * 4, 3)); sheet[:] = bg
    # the panel LEDs at 2x
    for i, (nm, on) in enumerate([('red', 0), ('red', 1), ('green', 0), ('green', 1)]):
        im = png_read(os.path.join(args.out, 'led_panel_%s_%s.png' % (nm, 'on' if on else 'off')))
        over(sheet, im, 2.0, i * T + T / 2, T / 2)
    png_write(os.path.join(args.out, 'contact_sheet_leds.png'), np.round(np.clip(sheet, 0, 255)).astype(np.uint8))


def do_ledbuttons_sheet(args, sub=''):
    bg = np.array([0x14, 0x14, 0x15], np.float64); T = 256
    states = [st[0] for st in LED_BUTTON['states']]
    sheet = np.zeros((T * len(states), T * 5, 3)); sheet[:] = bg
    base = os.path.join(args.out, sub)
    for ci, nm in enumerate(LED_BUTTON_COLOURS):
        for ri, st in enumerate(states):
            over(sheet, png_read(os.path.join(base, 'led_button_%s_%s.png' % (nm, st))), 1.0, ci * T + T / 2, ri * T + T / 2)
    png_write(os.path.join(base, 'contact_sheet_ledbuttons.png'), np.round(np.clip(sheet, 0, 255)).astype(np.uint8))


def remove_old_led_buttons(args):
    for nm in LED_BUTTON_COLOURS:
        for st in ('off', 'on'):
            p = os.path.join(args.out, 'led_button_%s_%s.png' % (nm, st))
            if os.path.exists(p):
                os.remove(p); print('deleted', os.path.basename(p))


def led_checks(args, report, groups=None):
    print('\n==== LED CHECKS ====')
    ss = LED_SS
    for key, spec, cols in (groups or LED_GROUPS):
        ups = sorted({u for (_, _, u) in led_states(spec)})
        if 'led_%s_lens_mask_%d' % (key, ups[0]) not in report:
            continue
        for up in ups:
            for what in ('lens', 'face', 'all'):
                m = report.get('led_%s_%s_mask_%d' % (key, what, up))
                if m is None:
                    continue
                print('%s%s %s mask: eq.diam %.2f px, width@row %.2f, centroid (%.2f, %.2f) -> centre %.2f px above image centre, bbox x%s y%s'
                      % (key, ' (up)' if up else (' (down)' if spec.get('oblique') else ''), what, m['eq_diam'] / ss, m['width_row'] / ss,
                         m['centroid'][0] / ss, m['centroid'][1] / ss, spec['frame'] / 2 - m['centroid'][1] / ss,
                         tuple(int(v / ss) for v in m['bbox'][0:2]), tuple(int(v / ss) for v in m['bbox'][2:4])))
        F = spec['frame']; yy, xx = np.mgrid[0:F, 0:F]; r = np.hypot(xx + 0.5 - F / 2, yy + 0.5 - F / 2)
        sfx = [st[0] for st in led_states(spec)]
        off_s = 'off_down' if 'off_down' in sfx else 'off'; on_s = 'on_down' if 'on_down' in sfx else 'on'
        for name in cols:
            for sf in sfx:
                im = png_read(os.path.join(args.out, '%s%s_%s.png' % (spec['prefix'], name, sf)))
                a = im[..., 3]; ys, xs = np.nonzero(a > 127)
                print('%s_%s_%s: size %s, alpha>0.5 bbox x(%d,%d) y(%d,%d), alpha any bbox x(%d,%d) y(%d,%d); corner alphas %s; max alpha on 1px border %d'
                      % (key, name, sf, im.shape[:2][::-1], xs.min(), xs.max() + 1, ys.min(), ys.max() + 1,
                         np.nonzero(a.max(0) > 0)[0].min(), np.nonzero(a.max(0) > 0)[0].max() + 1,
                         np.nonzero(a.max(1) > 0)[0].min(), np.nonzero(a.max(1) > 0)[0].max() + 1,
                         [a[0, 0], a[0, -1], a[-1, 0], a[-1, -1]],
                         max(a[0].max(), a[-1].max(), a[:, 0].max(), a[:, -1].max())))
            off = png_read(os.path.join(args.out, '%s%s_%s.png' % (spec['prefix'], name, off_s)))
            on = png_read(os.path.join(args.out, '%s%s_%s.png' % (spec['prefix'], name, on_s)))
            ao = off[..., 3].astype(np.float64) / 255; an = on[..., 3].astype(np.float64) / 255
            core = r < spec['ring'] / 2 - 0.5
            print('  %s: max |alpha %s-%s| inside ring %.4f; halo alpha at ring+1px %.2f; centre rgb off %s on %s'
                  % (name, on_s, off_s, np.abs(an - ao)[core].max(), an[(r > spec['ring'] / 2 + 0.5) & (r < spec['ring'] / 2 + 1.5)].max(),
                     tuple(off[F // 2, F // 2, :3]), tuple(on[F // 2, F // 2, :3])))


def final_checks(args, report):
    print('\n==== GEOMETRY CHECKS ====')
    for (label, frame, m, ss) in report.get('masks', []):
        print('%s: eq.diam %.2f px, width@row %.2f, centroid (%.2f, %.2f) -> centre %.2f px above image centre (frame %d), bbox x%s y%s'
              % (label, m['eq_diam'], m['width_row'], m['centroid'][0], m['centroid'][1], frame / 2 - m['centroid'][1], frame,
                 m['bbox'][0:2], m['bbox'][2:4]))
    for nm in ('knob_red', 'knob_navy', 'knob_cream', 'knob_black'):
        p = os.path.join(args.out, nm + '.png')
        if os.path.exists(p):
            im = png_read(p); a = im[..., 3]
            far = a[:16].max(), a[-16:].max(), a[:, :16].max(), a[:, -16:].max()
            ys, xs = np.nonzero(a > 127); ya, xa = np.nonzero(a > 0)
            print('%s: size %s, max alpha in 16px border %s, alpha at corners %s; alpha>0.5 bbox x(%d,%d) y(%d,%d); alpha>0 bbox x(%d,%d) y(%d,%d)'
                  % (nm, im.shape[:2][::-1], max(far), [a[0, 0], a[0, -1], a[-1, 0], a[-1, -1]], xs.min(), xs.max() + 1, ys.min(), ys.max() + 1,
                     xa.min(), xa.max() + 1, ya.min(), ya.max() + 1))
    for nm in ('button_up', 'button_down'):
        p = os.path.join(args.out, nm + '.png')
        if os.path.exists(p):
            im = png_read(p); a = im[..., 3].astype(np.float64) / 255.0
            yy, xx = np.mgrid[0:256, 0:256]
            r = np.hypot(xx + 0.5 - 128, yy + 0.5 - 128)
            ma = measure_mask(im)
            ys, xs = np.nonzero(a > 0.5); ya, xa = np.nonzero(a > 0)
            print('%s: size %s, alpha>0.5 bbox x(%d,%d) y(%d,%d), alpha>0 bbox x(%d,%d) y(%d,%d); min alpha inside r<96 (hole centre region): %.3f; '
                  'alpha outside r>101.5 outside the shadow: max %.4f (shadow falls there by design)'
                  % (nm, im.shape[:2][::-1], xs.min(), xs.max() + 1, ys.min(), ys.max() + 1, xa.min(), xa.max() + 1, ya.min(), ya.max() + 1,
                     a[r < 96].min(), a[r > 101.5].max()))
    pf = report.get('plate_file')
    if pf:
        with open(pf, 'rb') as f:
            d = f.read(40)
        if pf.endswith('.png'):
            w, h = struct.unpack('>II', d[16:24])
        else:
            w, h = bpy.data.images.load(pf).size
        print('faceplate: %s, %dx%d px, %d bytes' % (os.path.basename(pf), w, h, os.path.getsize(pf)))


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default='Resources/ui')
    ap.add_argument('--only', choices=['knobs', 'buttons', 'plate', 'leds', 'ledbuttons'])
    ap.add_argument('--preview', action='store_true')
    args = ap.parse_args(argv)
    args.out = os.path.abspath(args.out)
    os.makedirs(args.out, exist_ok=True)
    t0 = time.time(); report = {}
    with tempfile.TemporaryDirectory() as tmp:
        if args.only in (None, 'knobs'):
            do_knobs(args, tmp, report); print('knobs done %.1fs' % (time.time() - t0))
        if args.only in (None, 'buttons'):
            do_buttons(args, tmp, report); print('buttons done %.1fs' % (time.time() - t0))
        if args.only in (None, 'plate'):
            do_plate(args, tmp, report); print('plate done %.1fs' % (time.time() - t0))
        if args.only in (None, 'ledbuttons'):
            do_leds(args, tmp, report, LED_BTN_GROUPS); print('ledbuttons done %.1fs' % (time.time() - t0))
        if args.only in (None, 'leds'):
            do_leds(args, tmp, report); print('leds done %.1fs' % (time.time() - t0))
    if not args.preview:
        if args.only in (None, 'knobs', 'buttons'):
            do_sheet(args, report)
        if args.only in (None, 'leds'):
            do_leds_sheet(args)
            led_checks(args, report)
        if args.only in (None, 'ledbuttons'):
            do_ledbuttons_sheet(args)
            remove_old_led_buttons(args)
            led_checks(args, report, LED_BTN_GROUPS)
        if args.only not in ('leds', 'ledbuttons'):
            final_checks(args, report)
    elif args.only in (None, 'ledbuttons'):
        do_ledbuttons_sheet(args, '_preview')
    print('TOTAL RENDER TIME %.1f s' % (time.time() - t0))


main()
