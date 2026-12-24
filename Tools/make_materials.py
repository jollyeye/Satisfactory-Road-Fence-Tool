# Road Maker: creates simple tiling materials and assigns them to the buildables.
# The game's foundation materials sample texture atlases laid out for its own meshes, so on a
# procedural road they show the whole atlas (FICSIT tiles). These materials need no special UVs.
# Run inside the editor: UnrealEditor-Cmd.exe <uproject> -run=pythonscript -script=<this file>
import unreal

LOG_PATH = r"D:\SFMods\materials-log.txt"
_log = open(LOG_PATH, "w", encoding="utf-8")


def log(msg):
    _log.write(msg + "\n")
    _log.flush()
    unreal.log("[RoadMaker] " + msg)


ROOT = "/RoadMaker/Materials"
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty

# Without the editor window the asset registry may not have scanned the mod's folder yet.
unreal.AssetRegistryHelpers.get_asset_registry().scan_paths_synchronous(["/RoadMaker"], True)


def load_bp(name):
    """Load a Blueprint by full object path; does not depend on the registry having indexed it."""
    for path in ("/RoadMaker/Buildables/%s.%s" % (name, name), "/RoadMaker/Buildables/" + name):
        try:
            obj = unreal.load_asset(path)
        except Exception:
            obj = None
        if obj:
            return obj
    return None


def new_material(name):
    path = ROOT + "/" + name
    if eal.does_asset_exist(path):
        mat = eal.load_asset(path)
        MEL.delete_all_material_expressions(mat)
        # Settings outlive a rebuild: put back the default normal space (a material that dropped its world-space
        # normal would otherwise read its tangent-space normal as world space: every face lit as facing up).
        mat.set_editor_property("tangent_space_normal", True)
        log("Rebuilding " + path)
    else:
        mat = asset_tools.create_asset(name, ROOT, unreal.Material, unreal.MaterialFactoryNew())
        log("Created " + path)
    return mat


def node(mat, cls, x, y, **props):
    n = MEL.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def const(mat, v, x, y):
    return node(mat, unreal.MaterialExpressionConstant, x, y, r=v)


def color(mat, r, g, b, x, y):
    return node(mat, unreal.MaterialExpressionConstant3Vector, x, y, constant=unreal.LinearColor(r, g, b, 1.0))


def link(a, out, b, inp):
    MEL.connect_material_expressions(a, out, b, inp)


def noise_blend(mat, dark, light, scale, y):
    """Lerp between two colours with world-space noise: breaks up flat surfaces."""
    n = node(mat, unreal.MaterialExpressionNoise, -700, y, scale=scale, quality=1, levels=3,
             output_min=0.0, output_max=1.0, turbulence=True)
    a = color(mat, *dark, x=-700, y=y + 200)
    b = color(mat, *light, x=-700, y=y + 300)
    lerp = node(mat, unreal.MaterialExpressionLinearInterpolate, -400, y + 150)
    link(a, "", lerp, "A")
    link(b, "", lerp, "B")
    link(n, "", lerp, "Alpha")
    return lerp


# --- The game's own foundation textures --------------------------------------------------------
# Atlases laid out for the foundation meshes (seen in the real textures, 1024x1024):
#   asphalt BC/N: top-left square = asphalt top, bottom-left square = concrete side
#   concrete BC/N: bottom-left square = plain concrete (top-left has panel seams)
# Each square covers 4 m on a foundation (checked in game). It does not tile, so it is mirrored every 4 m (no seams),
# in world space, so roads, intersections and neighbouring pieces line up.
FOUNDATION_TEX = "/Game/FactoryGame/Buildable/Building/Foundation/"
ASPHALT_BC = FOUNDATION_TEX + "AsphaltSet/Textures/TX_AsphaltFoundation_BC"
ASPHALT_N = FOUNDATION_TEX + "AsphaltSet/Textures/TX_AsphaltFoundation_N"
CONCRETE_BC = FOUNDATION_TEX + "ConcreteSet/Textures/TX_Concrete_BC"
CONCRETE_N = FOUNDATION_TEX + "ConcreteSet/Textures/TX_Concrete_N"
RECT_TOP_LEFT = (3.0 / 1024, 3.0 / 1024, 494.0 / 1024, 494.0 / 1024)        # min u, min v, size u, size v
RECT_BOTTOM_LEFT = (3.0 / 1024, 530.0 / 1024, 494.0 / 1024, 490.0 / 1024)
PERIOD_CM = 400.0  # one atlas square per 4 m (matched to foundations in game)


def load_tex(path):
    try:
        t = unreal.load_asset(path)
    except Exception as e:
        t = None
        log("  ! cannot load %s: %s" % (path, e))
    if t:
        log("  texture %s compression=%s srgb=%s" % (path, t.get_editor_property("compression_settings"), t.get_editor_property("srgb")))
    return t


def sampler_for(tex):
    cs = tex.get_editor_property("compression_settings")
    if cs == unreal.TextureCompressionSettings.TC_NORMALMAP:
        return unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL
    if cs == unreal.TextureCompressionSettings.TC_GRAYSCALE:
        return unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE if not tex.get_editor_property("srgb") else unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE
    if not tex.get_editor_property("srgb"):
        return unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR
    return unreal.MaterialSamplerType.SAMPLERTYPE_COLOR


def custom(mat, code, out_type, inputs, x, y, desc):
    c = node(mat, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("output_type", out_type)
    c.set_editor_property("description", desc)
    lst = []
    for name in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", name)
        lst.append(ci)
    c.set_editor_property("inputs", lst)
    return c


# Planar world projection: top faces use XY; with Triplanar the dominant axis of the vertex normal
# picks XY, YZ or XZ (for the sides of the slab and the barriers).
# Roads (RW > 0.5, the road width in UV2) map along the curve instead: RUV = UV1 = (metres across,
# metres along the centre line), so the texture follows the road's bends.
ATLAS_UV_HLSL = r"""
float3 a = abs(N);
float2 p = WP.xy;
if (Tri > 0.5 && a.z < 0.7) { p = a.x > a.y ? WP.yz : WP.xz; }
if (RW > 0.5) { p = float2(RUV.y, -RUV.x) * 100.0; }   // turned 90 degrees: u along, v across
float2 h = frac(p / (2.0 * Period));
float2 m = 1.0 - abs(h * 2.0 - 1.0);
return Rect.xy + m * Rect.zw;
"""
# Normal map in world space, for the same planar/triplanar projection as AtlasUV: mirrored cells
# flip the map's X/Y, Str boosts the (faint) detail, Flat blends back to the vertex normal (lines).
WORLD_NORMAL_HLSL = r"""
float3 a = abs(N);
float2 p = WP.xy;
float3 U = float3(1, 0, 0);
float3 V = float3(0, 1, 0);
float3 W = float3(0, 0, N.z >= 0 ? 1 : -1);
// Walls (triplanar): the projected map is seen mirrored on two of the four facings (U, V, W turn the other
// way round), so its sideways tilt is turned with it; one sign per facing, matching the top's (hand 1).
float hand = 1.0;
if (Tri > 0.5 && a.z < 0.7)
{
    if (a.x > a.y) { p = WP.yz; U = float3(0, 1, 0); V = float3(0, 0, 1); W = float3(N.x >= 0 ? 1 : -1, 0, 0); hand = N.x >= 0 ? 1.0 : -1.0; }
    else           { p = WP.xz; U = float3(1, 0, 0); V = float3(0, 0, 1); W = float3(0, N.y >= 0 ? 1 : -1, 0); hand = N.y >= 0 ? -1.0 : 1.0; }
    // Lit around the wall's real facing, not the projection axis: a curved wall otherwise shaded like flat
    // east-west / north-south panels, the light jumping where it turned past 45 degrees.
    W = normalize(N);
    U = normalize(U - W * dot(U, W));
    V = normalize(V - W * dot(V, W));
}
if (RW > 0.5)
{
    // Along the road, turned 90 degrees: U = mesh tangent (forward), V = across (to the left),
    // W = surface normal.
    p = float2(RUV.y, -RUV.x) * 100.0;
    U = normalize(Tg);
    V = -normalize(cross(N, U));
    W = normalize(N);
}
float2 h = frac(p / (2.0 * Period));
float2 s = float2(h.x < 0.5 ? 1.0 : -1.0, h.y < 0.5 ? 1.0 : -1.0);
// Signs checked in game (the first guess lit bumps from the wrong side).
float3 n = normalize(-U * (T.x * s.x * Str * hand) + V * (T.y * s.y * Str) + W * max(T.z, 0.2));
return normalize(lerp(n, normalize(N), Flat));
"""
NORMAL_STRENGTH = 2.5


# Long roads keep UV1.y (metres along) small and carry the whole metres taken off in UV3.y, above the
# flags (0..3): the full metres along, at full precision in the shader (FRMMesh::WrapUV1X).
FULL_UV1_HLSL = r"""
float k = round(UV3.y);
return float2(UV1.x, UV1.y + (k - fmod(k, 4.0)));
"""


def full_uv1(mat, x, y):
    """UV1 of a road top with its full metres along (see FULL_UV1_HLSL)."""
    f = custom(mat, FULL_UV1_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV1", "UV3"], x + 150, y, "FullUV1")
    link(node(mat, unreal.MaterialExpressionTextureCoordinate, x - 150, y, coordinate_index=1), "", f, "UV1")
    link(node(mat, unreal.MaterialExpressionTextureCoordinate, x - 150, y + 80, coordinate_index=3), "", f, "UV3")
    return f


def road_inputs(mat, node_, road, x, y):
    """RUV / RW inputs of the atlas nodes: the road's UV1 / UV2 nodes, or zeros (world projection)."""
    if road:
        link(road[0], "", node_, "RUV")
        rw = node(mat, unreal.MaterialExpressionComponentMask, x, y, r=True, g=False, b=False, a=False)
        link(road[1], "", rw, "")
        link(rw, "", node_, "RW")
    else:
        link(node(mat, unreal.MaterialExpressionConstant2Vector, x, y), "", node_, "RUV")
        link(const(mat, 0.0, x, y + 60), "", node_, "RW")


def world_normal(mat, tex_n, rect, triplanar, flat, x, y, road=None):
    """Connects the atlas normal map (world space) to the material's Normal."""
    t = atlas_sample(mat, tex_n, rect, triplanar, x - 500, y, road)
    mat.set_editor_property("tangent_space_normal", False)
    wp = node(mat, unreal.MaterialExpressionWorldPosition, x - 300, y + 250)
    vn = node(mat, unreal.MaterialExpressionVertexNormalWS, x - 300, y + 330)
    wn = custom(mat, WORLD_NORMAL_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                ["T", "WP", "N", "Tri", "Period", "Flat", "Str", "RUV", "RW", "Tg"], x, y, "WorldNormal")
    road_inputs(mat, wn, road, x - 300, y + 700)
    link(node(mat, unreal.MaterialExpressionVertexTangentWS, x - 300, y + 820), "", wn, "Tg")
    link(t, "", wn, "T")
    link(wp, "", wn, "WP")
    link(vn, "", wn, "N")
    link(const(mat, 1.0 if triplanar else 0.0, x - 300, y + 410), "", wn, "Tri")
    link(const(mat, PERIOD_CM, x - 300, y + 480), "", wn, "Period")
    if flat is None:
        link(const(mat, 0.0, x - 300, y + 550), "", wn, "Flat")
    else:
        link(flat, "", wn, "Flat")
    link(const(mat, NORMAL_STRENGTH, x - 300, y + 620), "", wn, "Str")
    MEL.connect_material_property(wn, "", MP.MP_NORMAL)


def atlas_sample(mat, tex, rect, triplanar, x, y, road=None):
    """Texture sample of one atlas square, mirrored every 8 m in world space (or along the road)."""
    wp = node(mat, unreal.MaterialExpressionWorldPosition, x - 600, y)
    vn = node(mat, unreal.MaterialExpressionVertexNormalWS, x - 600, y + 100)
    uv = custom(mat, ATLAS_UV_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["WP", "N", "Rect", "Tri", "Period", "RUV", "RW"], x - 350, y, "AtlasUV")
    road_inputs(mat, uv, road, x - 600, y + 450)
    link(wp, "", uv, "WP")
    link(vn, "", uv, "N")
    rc = node(mat, unreal.MaterialExpressionConstant4Vector, x - 600, y + 200, constant=unreal.LinearColor(*rect))
    link(rc, "", uv, "Rect")
    link(const(mat, 1.0 if triplanar else 0.0, x - 600, y + 300), "", uv, "Tri")
    link(const(mat, PERIOD_CM, x - 600, y + 380), "", uv, "Period")
    ts = node(mat, unreal.MaterialExpressionTextureSample, x - 120, y)
    ts.set_editor_property("texture", tex)
    ts.set_editor_property("sampler_type", sampler_for(tex))
    link(uv, "", ts, "UVs")
    return ts


def finish(mat):
    MEL.recompile_material(mat)
    eal.save_loaded_asset(mat, only_if_is_dirty=False)


# --- Hologram fade (road surfaces) -------------------------------------------------------------
# Opacity mask = vertex alpha against a per-pixel dither pattern (interleaved gradient noise, moving
# every frame so the game's anti-aliasing smooths it into transparency). Ignored by the opaque
# materials themselves; their MI_*_Holo instances switch the blend mode to masked, so holograms show
# the real surface, fading where the mesh's vertex alpha drops. Built pieces have no vertex colours
# (alpha 1): unchanged.
HOLO_DITHER_HLSL = r"""
float2 p = Parameters.SvPosition.xy + 5.588238 * float(View.StateFrameIndexMod8);
float n = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
return A > n ? 1.0 : 0.0;
"""


def holo_fade(mat):
    vc = node(mat, unreal.MaterialExpressionVertexColor, -900, 1400)
    d = custom(mat, HOLO_DITHER_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT1, ["A"], -600, 1400, "HoloDither")
    link(vc, "A", d, "A")
    MEL.connect_material_property(d, "", MP.MP_OPACITY_MASK)


def holo_instance(mat):
    """MI_<name>_Holo: the same material, masked (the fade above takes effect)."""
    name = "MI_" + mat.get_name()[2:] + "_Holo" if mat.get_name().startswith("M_") else "MI_" + mat.get_name() + "_Holo"
    path = ROOT + "/" + name
    if eal.does_asset_exist(path):
        mi = eal.load_asset(path)
    else:
        mi = asset_tools.create_asset(name, ROOT, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, mat)
    ov = mi.get_editor_property("base_property_overrides")
    ov.set_editor_property("override_blend_mode", True)
    ov.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    # Two-sided: the hologram is seen from any angle (from below, through slopes).
    ov.set_editor_property("override_two_sided", True)
    ov.set_editor_property("two_sided", True)
    mi.set_editor_property("base_property_overrides", ov)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi, only_if_is_dirty=False)
    log("Hologram instance " + path)


# --- Asphalt: dark, rough, fine grain ------------------------------------------------------
# Lane markings come from the mesh: UV1 = (metres across, metres along), UV2 = (road width m,
# side line inset m), UV3 = (lanes, side lines 0/1). Lanes 0 (intersections) = no markings.
MARKINGS_HLSL = r"""
float u = UV1.x; float v = UV1.y;
float W = UV2.x; float e = UV2.y;
float N = round(UV3.x);
float flags = fmod(round(UV3.y), 4.0);  // 1 = side lines, 2 = continuous dividers (+ metres along kept here, x4)
float sides = fmod(flags, 2.0);
float continuous = flags > 1.5 ? 1.0 : 0.0;
if (N < 0.5 || W < 0.5) return float2(0, 0);
float hw = 0.075;                       // 15 cm wide lines
float aa = max(fwidth(u), 0.002);
float side = 0;
float mid = 0;
if (sides > 0.5)
{
    float d = min(abs(u - e), abs(u - (W - e)));
    side = 1 - smoothstep(hw - aa, hw + aa, d);
}
float le = sides > 0.5 ? e : 0.0;      // no side lines: lanes use the whole width
float L = W - 2 * le;
if (N > 1.5 && L > 0.1)
{
    float t = (u - le) / L * N;
    float k = clamp(round(t), 1, N - 1);
    float d = abs(t - k) * L / N;
    float lineMask = 1 - smoothstep(hw - aa, hw + aa, d);
    // 3 m dash, 6 m gap; each road fits whole cycles, stretched by DS (custom primitive data 32, set per road), and
    // starts and ends half way through a gap (3 m dash centred in each cycle): the next road's dashes follow evenly.
    float ds = DS > 0.01 ? DS : 1.0;
    float vd = v / ds;
    float p = frac((vd + 6.0) / 9.0) * 9.0;
    float av = max(fwidth(vd), 0.002);
    float dash = smoothstep(0, av, p) * (1 - smoothstep(3 - av, 3 + av, p));
    mid = lineMask * max(dash, continuous);
}
return float2(saturate(mid), saturate(side));
"""

def dash_scale(mat, x, y):
    """The road's dash scale (ARMBuildableRoad::DashScaleIndex = 32), 1 where none is pushed."""
    p = node(mat, unreal.MaterialExpressionScalarParameter, x, y, parameter_name="DashScale", default_value=1.0)
    p.set_editor_property("use_custom_primitive_data", True)
    p.set_editor_property("primitive_data_index", 32)
    return p


asphalt = new_material("M_RoadAsphalt")
tex_bc = load_tex(ASPHALT_BC)
tex_n = load_tex(ASPHALT_N)
uv1 = full_uv1(asphalt, -1300, 600)
uv2 = node(asphalt, unreal.MaterialExpressionTextureCoordinate, -1100, 700, coordinate_index=2)
# Roads: the asphalt follows the curve (UV1 metres across / along); intersections (no UV2 width)
# keep the world projection.
road_uv = (uv1, uv2)
if tex_bc:
    base = atlas_sample(asphalt, tex_bc, RECT_TOP_LEFT, False, -700, -400, road_uv)
else:
    base = noise_blend(asphalt, (0.025, 0.025, 0.027), (0.06, 0.06, 0.062), 0.08, 0)

uv3 = node(asphalt, unreal.MaterialExpressionTextureCoordinate, -1100, 800, coordinate_index=3)
marks = node(asphalt, unreal.MaterialExpressionCustom, -800, 650)
marks.set_editor_property("code", MARKINGS_HLSL)
marks.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT2)
marks.set_editor_property("description", "LaneMarkings")
inputs = []
for name in ("UV1", "UV2", "UV3", "DS"):
    ci = unreal.CustomInput()
    ci.set_editor_property("input_name", name)
    inputs.append(ci)
marks.set_editor_property("inputs", inputs)
link(uv1, "", marks, "UV1")
link(uv2, "", marks, "UV2")
link(uv3, "", marks, "UV3")
link(dash_scale(asphalt, -1100, 900), "", marks, "DS")

# Customizer colours, pushed by ARMBuildableRoad as custom primitive data (24 = primary, 28 =
# secondary). The defaults (off-white) show when no colour has been pushed.
def cpd_color(name, index, y):
    p = node(asphalt, unreal.MaterialExpressionVectorParameter, -600, y,
             parameter_name=name, default_value=unreal.LinearColor(0.8, 0.8, 0.76, 1.0))
    p.set_editor_property("use_custom_primitive_data", True)
    p.set_editor_property("primitive_data_index", index)
    return p

primary = cpd_color("MiddleLineColor", 24, 900)
secondary = cpd_color("SideLineColor", 28, 1000)
mid_mask = node(asphalt, unreal.MaterialExpressionComponentMask, -550, 650, r=True, g=False, b=False, a=False)
side_mask = node(asphalt, unreal.MaterialExpressionComponentMask, -550, 750, r=False, g=True, b=False, a=False)
link(marks, "", mid_mask, "")
link(marks, "", side_mask, "")

with_sides = node(asphalt, unreal.MaterialExpressionLinearInterpolate, -350, 150)
link(base, "", with_sides, "A")
link(secondary, "", with_sides, "B")
link(side_mask, "", with_sides, "Alpha")
col = node(asphalt, unreal.MaterialExpressionLinearInterpolate, -200, 150)
link(with_sides, "", col, "A")
link(primary, "", col, "B")
link(mid_mask, "", col, "Alpha")
MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)

any_line = node(asphalt, unreal.MaterialExpressionMax, -350, 450)
link(mid_mask, "", any_line, "A")
link(side_mask, "", any_line, "B")
rough = node(asphalt, unreal.MaterialExpressionLinearInterpolate, -200, 400)
link(const(asphalt, 0.85, -500, 350), "", rough, "A")
link(const(asphalt, 0.6, -500, 420), "", rough, "B")
link(any_line, "", rough, "Alpha")
MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)

if tex_bc and tex_n:
    # Flat where lines are painted.
    world_normal(asphalt, tex_n, RECT_TOP_LEFT, False, any_line, -250, 1300, road_uv)
holo_fade(asphalt)
finish(asphalt)
holo_instance(asphalt)
log("Asphalt with lane markings")

# --- Concrete: light grey, slightly mottled --------------------------------------------------
concrete = new_material("M_RoadConcrete")
tex_c = load_tex(CONCRETE_BC)
tex_cn = load_tex(CONCRETE_N)
if tex_c:
    base = atlas_sample(concrete, tex_c, RECT_BOTTOM_LEFT, True, -700, 0)
    if tex_cn:
        world_normal(concrete, tex_cn, RECT_BOTTOM_LEFT, True, None, -250, 900)
else:
    base = noise_blend(concrete, (0.32, 0.31, 0.29), (0.45, 0.44, 0.42), 0.02, 0)
MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(concrete, 0.9, -300, 400), "", MP.MP_ROUGHNESS)
holo_fade(concrete)
finish(concrete)
holo_instance(concrete)

# --- Concrete fence wall: the game's concrete wall texture, painted with the customizer colour -----
# The wall mesh carries UV1 = (metres along, metres up from its base), so the texture follows the
# curve. Layout of TX_WallSetConcrete_01 (read from the real texture): one HALF of an 8 m x 4 m wall
# panel, with the panel centre at u = 0 and the panel edge at u ~ 0.856; mirrored for the other
# half. About 0.214 texture units per metre; the top of the wall at v ~ 0.021, the bottom at ~0.888.
# Paint: the wall pushes its primary colour as custom primitive data 24. Like the game's concrete
# walls (compared in game with the same swatches), paint only stains the concrete: the texture is
# multiplied by lerp(white, paint, WALL_PAINT_AMOUNT), so blue gives a bluish grey, red a reddish tan.
WALL_TEX = "/Game/FactoryGame/Buildable/Building/Wall/ConcreteWallSet/Textures/"
WALL_BC = WALL_TEX + "TX_WallSetConcrete_01_BC"
WALL_N = WALL_TEX + "TX_WallSetConcrete_01_N"
WALL_PAINT_REF = 0.85     # default paint (no colour pushed yet): light grey
WALL_PAINT_AMOUNT = 0.45
WALL_UV_HLSL = r"""
float p = frac(UV1.x / 8.0) * 8.0 - 4.0;          // metres from the panel centre
float u = abs(p) * 0.214;
float v = 0.021 + (4.0 - clamp(UV1.y, 0.0, 4.0)) * 0.21675;
return float2(u, v);
"""
# World-space normal from the map: the mesh tangent A already runs the way the texture's +u grows
# (away from the panel centre), +v runs down. Signs as for the foundation textures (checked in game
# there): red tilts towards -u, green towards +v.
WALL_NORMAL_HLSL = r"""
float s = 1.0;
float3 Along = normalize(A);
float3 Up = float3(0, 0, 1);
float3 n = N * max(T.z, 0.2) - Along * (s * T.x * Str) - Up * (T.y * Str);
return normalize(n);
"""
fwall = new_material("M_RoadFenceWall")
tex_wbc = load_tex(WALL_BC)
tex_wn = load_tex(WALL_N)
fu1 = node(fwall, unreal.MaterialExpressionTextureCoordinate, -1300, 0, coordinate_index=1)
fuv = custom(fwall, WALL_UV_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV1"], -1050, 0, "WallUV")
link(fu1, "", fuv, "UV1")
if tex_wbc:
    fbase = node(fwall, unreal.MaterialExpressionTextureSample, -800, 0)
    fbase.set_editor_property("texture", tex_wbc)
    fbase.set_editor_property("sampler_type", sampler_for(tex_wbc))
    link(fuv, "", fbase, "UVs")
else:
    fbase = noise_blend(fwall, (0.32, 0.31, 0.29), (0.45, 0.44, 0.42), 0.02, 0)
if tex_wn:
    fwall.set_editor_property("tangent_space_normal", False)
    fn = node(fwall, unreal.MaterialExpressionTextureSample, -800, 500)
    fn.set_editor_property("texture", tex_wn)
    fn.set_editor_property("sampler_type", sampler_for(tex_wn))
    link(fuv, "", fn, "UVs")
    fwn = custom(fwall, WALL_NORMAL_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["T", "UV1", "N", "A", "Str"], -400, 600, "WallNormal")
    link(fn, "", fwn, "T")
    link(fu1, "", fwn, "UV1")
    link(node(fwall, unreal.MaterialExpressionVertexNormalWS, -700, 800), "", fwn, "N")
    link(node(fwall, unreal.MaterialExpressionVertexTangentWS, -700, 880), "", fwn, "A")
    link(const(fwall, 1.5, -700, 960), "", fwn, "Str")
    MEL.connect_material_property(fwn, "", MP.MP_NORMAL)
fpaint = node(fwall, unreal.MaterialExpressionVectorParameter, -700, 300,
              parameter_name="PaintColor", default_value=unreal.LinearColor(WALL_PAINT_REF, WALL_PAINT_REF, WALL_PAINT_REF, 1.0))
fpaint.set_editor_property("use_custom_primitive_data", True)
fpaint.set_editor_property("primitive_data_index", 24)
fdetail = node(fwall, unreal.MaterialExpressionLinearInterpolate, -500, 100)
link(const(fwall, 1.0, -700, 150), "", fdetail, "A")
link(fpaint, "", fdetail, "B")
link(const(fwall, WALL_PAINT_AMOUNT, -700, 200), "", fdetail, "Alpha")
fmul = node(fwall, unreal.MaterialExpressionMultiply, -350, 150)
link(fbase, "", fmul, "A")
link(fdetail, "", fmul, "B")
fsat = node(fwall, unreal.MaterialExpressionSaturate, -200, 150)
link(fmul, "", fsat, "")
MEL.connect_material_property(fsat, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(fwall, 0.85, -300, 400), "", MP.MP_ROUGHNESS)
finish(fwall)
log("Concrete fence wall (paintable)")

# The temporary texture-dump materials (used during development) are removed from the mod.
for old in ("M_RM_TextureDump", "M_RM_TextureDumpN"):
    if eal.does_asset_exist(ROOT + "/" + old):
        eal.delete_asset(ROOT + "/" + old)
        log("Deleted " + ROOT + "/" + old)

# --- Cement blocks: the concrete of the concrete road's top, with block joints ----------------------
# The colour is the plain square of the game's foundation concrete atlas, as on the concrete road's top
# (M_RoadPavers, without its block pattern), projected from the side here (triplanar, 4 m per square,
# mirrored). No concrete normal map: on the road's sides it makes the concrete blotchy (tested 2026-11-14).
# The barrier's corners are rounded in the lighting by the mesh (RMGeometry::ExtrudeProfileBeveled:
# 2.5 cm bevel strips whose normals turn to the next face).
# The fence mesh carries UV1 = (metres along, 1 on end caps) and UV2.x = block length (m). Each joint
# is a thin dark groove with a small bevel on both blocks (the normal tilts along the fence).
JOINT_HLSL = r"""
float L = max(UV2.x, 0.1);
float a = frac(UV1.x / L);
float d = min(a, 1.0 - a) * L;          // metres to the nearest joint
float side = a < 0.5 ? -1.0 : 1.0;      // just after a joint the face tilts back towards it
float open = 1.0 - saturate(UV1.y);     // no joints on the end caps
float gap = 0.006;                      // half width of the groove
float bevel = 0.025;
float aa = max(fwidth(UV1.x), 0.0005);
float groove = open * (1.0 - smoothstep(gap - aa, gap + aa, d));
float slope = open * (1.0 - smoothstep(gap, gap + bevel, d)) * side;
return float2(groove, slope);
"""
# World-space normal: the concrete normal map turned onto the real (smooth) surface normal N, plus the
# joint bevels tilting along the fence (tangent Tg).
JERSEY_NORMAL_HLSL = r"""
float3 Nn = normalize(N);
float3 a = abs(Nn);
float2 p = WP.xy;
float3 U = float3(1, 0, 0);
float3 V = float3(0, 1, 0);
if (a.z < 0.7)
{
    if (a.x > a.y) { p = WP.yz; U = float3(0, 1, 0); V = float3(0, 0, 1); }
    else           { p = WP.xz; U = float3(1, 0, 0); V = float3(0, 0, 1); }
}
float2 h = frac(p / (2.0 * Period));
float2 s = float2(h.x < 0.5 ? 1.0 : -1.0, h.y < 0.5 ? 1.0 : -1.0);
float3 Uo = normalize(U - Nn * dot(U, Nn));
float3 Vo = normalize(V - Nn * dot(V, Nn) - Uo * dot(V, Uo));
float3 n = normalize(-Uo * (T.x * s.x * Str) + Vo * (T.y * s.y * Str) + Nn * max(T.z, 0.2));
return normalize(n + normalize(Tg) * (J * 0.8));
"""
jersey = new_material("M_RoadJersey")
tex_jc = load_tex(CONCRETE_BC)
tex_jn = None  # no concrete normal map (see above); JERSEY_NORMAL_HLSL kept for a later try
if tex_jc:
    jbase = atlas_sample(jersey, tex_jc, RECT_BOTTOM_LEFT, True, -700, 0)
else:
    jbase = noise_blend(jersey, (0.34, 0.33, 0.31), (0.47, 0.46, 0.44), 0.12, 0)
ju1 = node(jersey, unreal.MaterialExpressionTextureCoordinate, -1100, 600, coordinate_index=1)
ju2 = node(jersey, unreal.MaterialExpressionTextureCoordinate, -1100, 700, coordinate_index=2)
joint = custom(jersey, JOINT_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV1", "UV2"], -800, 650, "BlockJoints")
link(ju1, "", joint, "UV1")
link(ju2, "", joint, "UV2")
jgroove = node(jersey, unreal.MaterialExpressionComponentMask, -550, 600, r=True, g=False, b=False, a=False)
jslope = node(jersey, unreal.MaterialExpressionComponentMask, -550, 750, r=False, g=True, b=False, a=False)
link(joint, "", jgroove, "")
link(joint, "", jslope, "")
# Groove: the concrete a bit darker (shadowed), not black.
jshade = node(jersey, unreal.MaterialExpressionMultiply, -450, 250)
link(jbase, "", jshade, "A")
link(const(jersey, 0.6, -600, 300), "", jshade, "B")
jdark = node(jersey, unreal.MaterialExpressionLinearInterpolate, -300, 100)
link(jbase, "", jdark, "A")
link(jshade, "", jdark, "B")
link(jgroove, "", jdark, "Alpha")
MEL.connect_material_property(jdark, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(jersey, 0.9, -300, 400), "", MP.MP_ROUGHNESS)
if tex_jn:
    jersey.set_editor_property("tangent_space_normal", False)
    jt = atlas_sample(jersey, tex_jn, RECT_BOTTOM_LEFT, True, -1000, 1000)
    jn = custom(jersey, JERSEY_NORMAL_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                ["T", "WP", "N", "Tg", "Period", "Str", "J"], -300, 900, "ConcreteNormal")
    link(jt, "", jn, "T")
    link(node(jersey, unreal.MaterialExpressionWorldPosition, -600, 1150), "", jn, "WP")
    link(node(jersey, unreal.MaterialExpressionVertexNormalWS, -600, 1230), "", jn, "N")
    link(node(jersey, unreal.MaterialExpressionVertexTangentWS, -600, 1310), "", jn, "Tg")
    link(const(jersey, PERIOD_CM, -600, 1390), "", jn, "Period")
    link(const(jersey, NORMAL_STRENGTH, -600, 1460), "", jn, "Str")
    link(jslope, "", jn, "J")
    MEL.connect_material_property(jn, "", MP.MP_NORMAL)
else:
    # Tangent-space normal: tilt along the fence on the joint bevels.
    jn = custom(jersey, r"""return normalize(float3(S * 0.8, 0, 1));""", unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["S"], -300, 750, "BevelNormal")
    link(jslope, "", jn, "S")
    MEL.connect_material_property(jn, "", MP.MP_NORMAL)
finish(jersey)
log("Cement blocks: game concrete, block joints, rounded corners")

# --- Galvanised steel ------------------------------------------------------------------------
steel = new_material("M_RoadSteel")
base = noise_blend(steel, (0.45, 0.46, 0.47), (0.6, 0.61, 0.62), 0.05, 0)
MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(steel, 1.0, -300, 400), "", MP.MP_METALLIC)
MEL.connect_material_property(const(steel, 0.45, -300, 500), "", MP.MP_ROUGHNESS)
finish(steel)

# --- Wire grid: chain-link mesh on a single two-sided sheet --------------------------------------
# u = metres along the fence (UV1.x), v = world height in metres, so the diamonds stay upright on
# slopes. Two families of diagonal wires; each wire is shaded as a round wire (normal across it), and
# at every crossing one wire goes over and the other under, alternating like a woven chain-link fence
# (the wire on top wins; the wires bend up / down towards the crossings, which tilts their normal).
# Output: x = opacity mask (wires 1, holes 0), yzw = world-space normal.
# Matte metal like the back of the game's signs (the big plain panel of the real TX_DigitalSign_BC / _Refl: colour
# 118 grey, metallic 0.86, roughness 0.41); chrome was too shiny (tested 2026-11-14).
DIAMOND_HLSL = r"""
float u = UV1.x;
float v = WP.z / 100.0;
float cell = 0.117;                              // diamond size (m, along each diagonal axis)
float wire = 0.0078;                             // wire radius (m)
float2 p = float2(u + v, u - v) * 0.70710678 / cell;
float2 idx = floor(p + 0.5);                     // which wire of each family is nearest
float2 o = (p - idx) * cell;                     // signed distance (m) to it: x for family A, y for family B
float2 sN = o / wire;                            // -1..1 inside the wire
// Weave: A over B where idx.x + idx.y is even, under where odd (checkerboard of crossings).
float wa = cos(3.14159265 * (p.y + idx.x));
float wb = -cos(3.14159265 * (p.x + idx.y));
float bend = 0.8;                                // how far a wire bends (in wire radii)
float za = sqrt(saturate(1.0 - sN.x * sN.x)) + bend * wa;
float zb = sqrt(saturate(1.0 - sN.y * sN.y)) + bend * wb;
float aa = max(fwidth(p.x) * cell, 0.0005);
float inA = 1.0 - smoothstep(wire - aa, wire + aa, abs(o.x));
float inB = 1.0 - smoothstep(wire - aa, wire + aa, abs(o.y));
bool topA = (inA > 0.5 && (inB < 0.5 || za >= zb));
// Directions in the sheet (u along, v up): A runs along (1,-1), its across is (1,1); B the other way.
float2 acrossA = float2(0.70710678, 0.70710678);
float2 alongA = float2(0.70710678, -0.70710678);
float2 acrossB = float2(0.70710678, -0.70710678);
float2 alongB = float2(0.70710678, 0.70710678);
// Picks between the two wires by lerp, not "? :": DirectX 11's shader compiler crashes ("Negate modifier not
// allowed") when a negated or abs() value goes into a ? : choice (UE 5.6, 2026-11-21).
float fa = topA ? 1.0 : 0.0;
float t = lerp(sN.y, sN.x, fa);
float s = lerp(sin(3.14159265 * (p.x + idx.y)), -sin(3.14159265 * (p.y + idx.x)), fa);
float slope = bend * 3.14159265 * wire / cell * s; // height change along the wire (bend)
float2 acr = lerp(acrossB, acrossA, fa);
float2 alg = lerp(alongB, alongA, fa);
float tc = clamp(t, -0.95, 0.95);
float2 n2 = acr * tc - alg * slope;
// World-space normal, the same on every fence whichever way its sheet faces (a fence's sheet faces one way or the
// other depending on its side of the road, which flipped tangent-space up / down between fences, tested 2026-11-14):
// along = the mesh tangent (the way UV1.x grows), up = world up (v is the world height), out = the sheet's normal
// turned towards the camera (the sheet is two-sided).
float3 Tw = normalize(Tg - float3(0, 0, 1) * dot(Tg, float3(0, 0, 1)));
float3 Nw = normalize(N);
Nw *= dot(Nw, C) < 0.0 ? -1.0 : 1.0;
float3 n = normalize(Tw * n2.x + float3(0, 0, 1) * n2.y + Nw * sqrt(saturate(1.0 - tc * tc)));
return float4(max(inA, inB), n);
"""
# Shade of the wire you see (multiplies the chrome colour): a wire darkens where it dips under the other one,
# and the wire on top casts a shadow on the one below, a band about one wire wide on each side of it.
CHAINLINK_SHADE_HLSL = r"""
float u = UV1.x;
float v = WP.z / 100.0;
float cell = 0.117;
float wire = 0.0078;
float2 p = float2(u + v, u - v) * 0.70710678 / cell;
float2 idx = floor(p + 0.5);
float2 o = (p - idx) * cell;
float2 sN = o / wire;
float wa = cos(3.14159265 * (p.y + idx.x));
float wb = -cos(3.14159265 * (p.x + idx.y));
float bend = 0.8;
float za = sqrt(saturate(1.0 - sN.x * sN.x)) + bend * wa;
float zb = sqrt(saturate(1.0 - sN.y * sN.y)) + bend * wb;
bool inA = abs(o.x) < wire;
bool inB = abs(o.y) < wire;
bool topA = inA && (!inB || za >= zb);
float fa = topA ? 1.0 : 0.0;                    // lerp, not ? : (DirectX 11 compiler bug, see DIAMOND_HLSL)
float w = lerp(wb, wa, fa);                     // +1 where this wire is on top, -1 where it is underneath
float dip = lerp(0.55, 1.0, saturate(w * 0.5 + 0.5));
// Shadow of the other wire, where that one is on top (its weave > 0) and this pixel is next to it.
float dOther = lerp(abs(o.x), abs(o.y), fa);
float otherTop = lerp(wa, wb, fa);
float shadow = (1.0 - smoothstep(wire, wire * 2.2, dOther)) * saturate(otherTop);
return dip * (1.0 - 0.6 * shadow);
"""
grid = new_material("M_RoadGridFence")
grid.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
grid.set_editor_property("two_sided", True)
grid.set_editor_property("opacity_mask_clip_value", 0.4)
gu1 = node(grid, unreal.MaterialExpressionTextureCoordinate, -1100, 0, coordinate_index=1)
gwp = node(grid, unreal.MaterialExpressionWorldPosition, -1100, 120)
grid.set_editor_property("tangent_space_normal", False)
dia = custom(grid, DIAMOND_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT4, ["UV1", "WP", "Tg", "N", "C"], -750, 0, "ChainLink")
link(gu1, "", dia, "UV1")
link(gwp, "", dia, "WP")
link(node(grid, unreal.MaterialExpressionVertexTangentWS, -1100, 240), "", dia, "Tg")
link(node(grid, unreal.MaterialExpressionVertexNormalWS, -1100, 320), "", dia, "N")
link(node(grid, unreal.MaterialExpressionCameraVectorWS, -1100, 400), "", dia, "C")
gmask = node(grid, unreal.MaterialExpressionComponentMask, -450, 0, r=True, g=False, b=False, a=False)
gnorm = node(grid, unreal.MaterialExpressionComponentMask, -450, 150, r=False, g=True, b=True, a=True)
link(dia, "", gmask, "")
link(dia, "", gnorm, "")
MEL.connect_material_property(gmask, "", MP.MP_OPACITY_MASK)
# Low quality (graphics settings): no round wires, the flat sheet's normal (turned to the camera), like the road looks.
g_flat = custom(grid, "float3 n = normalize(N); return n * (dot(n, C) < 0.0 ? -1.0 : 1.0);", unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                ["N", "C"], -450, 600, "FlatSheetNormal")
link(node(grid, unreal.MaterialExpressionVertexNormalWS, -650, 600), "", g_flat, "N")
link(node(grid, unreal.MaterialExpressionCameraVectorWS, -650, 680), "", g_flat, "C")
g_qs = node(grid, unreal.MaterialExpressionQualitySwitch, -200, 150)
link(gnorm, "", g_qs, "Default")
link(g_flat, "", g_qs, "Low")
MEL.connect_material_property(g_qs, "", MP.MP_NORMAL)
gshade = custom(grid, CHAINLINK_SHADE_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT1, ["UV1", "WP"], -750, 400, "ChainLinkShade")
link(gu1, "", gshade, "UV1")
link(gwp, "", gshade, "WP")
gcol = node(grid, unreal.MaterialExpressionMultiply, -200, 300)
link(color(grid, 0.181, 0.181, 0.180, -450, 300), "", gcol, "A")
link(gshade, "", gcol, "B")
MEL.connect_material_property(gcol, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(gshade, "", MP.MP_AMBIENT_OCCLUSION)
MEL.connect_material_property(const(grid, 0.86, -300, 400), "", MP.MP_METALLIC)
MEL.connect_material_property(const(grid, 0.41, -300, 500), "", MP.MP_ROUGHNESS)
finish(grid)

# --- Overlay: picked / aimed road ends of the intersection tool ---------------------------------
# Unlit, drawn over everything (no depth test), colour from the mesh's vertex colours.
overlay = new_material("M_RM_Overlay")
overlay.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
overlay.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
overlay.set_editor_property("two_sided", True)
for prop in ("disable_depth_test", "allow_negative_emissive_color"):
    try:
        overlay.set_editor_property(prop, prop == "disable_depth_test")
    except Exception as e:
        log("  ! overlay %s: %s" % (prop, e))
ovc = node(overlay, unreal.MaterialExpressionVertexColor, -500, 0)
MEL.connect_material_property(ovc, "", MP.MP_EMISSIVE_COLOR)
MEL.connect_material_property(const(overlay, 1.0, -500, 200), "", MP.MP_OPACITY)
finish(overlay)

# --- Build glow: the bright front of a piece's build animation ----------------------------------
# Unlit, additive, depth tested (hidden behind walls), colour from the vertex colours x 4.
glow = new_material("M_RM_BuildGlow")
glow.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
glow.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
glow.set_editor_property("two_sided", True)
gvc = node(glow, unreal.MaterialExpressionVertexColor, -600, 0)
gmul = node(glow, unreal.MaterialExpressionMultiply, -300, 0)
link(gvc, "", gmul, "A")
link(const(glow, 4.0, -600, 200), "", gmul, "B")
MEL.connect_material_property(gmul, "", MP.MP_EMISSIVE_COLOR)
finish(glow)

# Guard rail beam: the game's H-beam material (paintable with swatches like the game's beams; the gantry's
# H-beams take paint the same way). The posts keep Road Maker's galvanised steel.
game_beam_mat = None
for path in ("/Game/FactoryGame/Buildable/Building/Pillars/Material/MI_Beam_04.MI_Beam_04",
             "/Game/FactoryGame/Buildable/Building/Pillars/Material/MI_Beam_04"):
    try:
        game_beam_mat = unreal.load_asset(path)
    except Exception:
        game_beam_mat = None
    if game_beam_mat:
        log("Guard rail beam uses the game's material " + path)
        break
if not game_beam_mat:
    log("  ! game H-beam material not found, the guard rail uses M_RoadSteel")

# Guard rail posts, grid fence posts and tubes: the game's sign pole material (MI_ConveyorPole_01, the chrome-like steel of the poles that hold
# signs), with our own normal map: flat (T_RM_FlatNormal), since the pole's is laid out for the pole mesh. The posts'
# rounded edges come from the mesh (RMGeometry::AddBeveledPost).
post_mat = None
POLE_MAT = "/Game/FactoryGame/Buildable/Factory/ConveyorPole/Material/MI_ConveyorPole_01"
flat_n = None
try:
    flat_n = unreal.load_asset("/RoadMaker/Icons/T_RM_FlatNormal.T_RM_FlatNormal")
except Exception:
    flat_n = None
if eal.does_asset_exist(POLE_MAT):
    pole_parent = eal.load_asset(POLE_MAT)
    pm_path = ROOT + "/MI_RM_GuardRailPost"
    post_mat = eal.load_asset(pm_path) if eal.does_asset_exist(pm_path) else None
    if not post_mat:
        post_mat = asset_tools.create_asset("MI_RM_GuardRailPost", ROOT, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(post_mat, pole_parent)
    if flat_n:
        MEL.set_material_instance_texture_parameter_value(post_mat, "Normal", flat_n)
    else:
        log("  ! T_RM_FlatNormal missing: the posts keep the pole's normal map")
    MEL.update_material_instance(post_mat)
    eal.save_loaded_asset(post_mat, only_if_is_dirty=False)
    log("Guard rail posts: the sign pole material with a flat normal map")
else:
    log("  ! sign pole material not found, the guard rail posts use M_RoadSteel")

# The game's own concrete wall material: the wall mesh carries the same texture layout (UV0) and the
# wall passes the paint to it the way the game does, so it looks and paints like the game's walls.
# Road Maker's M_RoadFenceWall stays as the fallback.
game_wall_mat = None
for path in ("/Game/FactoryGame/Buildable/Building/Wall/ConcreteWallSet/MI_WallSetConcrete_8x4.MI_WallSetConcrete_8x4",
             "/Game/FactoryGame/Buildable/Building/Wall/ConcreteWallSet/MI_WallSetConcrete_8x4"):
    try:
        game_wall_mat = unreal.load_asset(path)
    except Exception:
        game_wall_mat = None
    if game_wall_mat:
        log("Fence wall uses the game's material " + path)
        break
if not game_wall_mat:
    log("  ! game wall material not found, the fence wall uses M_RoadFenceWall")
game_wall_mats = {}
for key, path in (("ficsit", "/Game/FactoryGame/Buildable/Building/Wall/FicsitWallSet/MI_WallSetOrange_8x1.MI_WallSetOrange_8x1"),
                  ("steel", "/Game/FactoryGame/Buildable/Building/Wall/SteelWallSet/MI_SteelWall_8x4.MI_SteelWall_8x4")):
    try:
        m = unreal.load_asset(path)
    except Exception:
        m = None
    log(("Fence wall %s uses " % key) + (path if m else "a fallback (not found: %s)" % path))
    if m:
        game_wall_mats[key] = m

# The 1 m steel fence wall (1.5.0): the game's 1 m steel wall has no material of its own (none found 2026-11-21),
# it uses MI_SteelWall_8x4 with its own layout (see ARMBuildableFence::GetWallLayout); kept looking in case one appears.
steel_low_mat = None
# The game's 1 m steel wall itself: its mesh's materials (the wall may use another instance than the 4 m one).
try:
    _reg = unreal.AssetRegistryHelpers.get_asset_registry()
    _all = _reg.get_assets(unreal.ARFilter(package_paths=["/Game/FactoryGame/Buildable/Building"], recursive_paths=True))
    for _h in _all:
        _n = str(_h.asset_name).lower()
        if "steel" in _n and ("8x1" in _n or "_1m" in _n):
            _cls = str(_h.asset_class_path.asset_name) if hasattr(_h, "asset_class_path") else str(getattr(_h, "asset_class", ""))
            log("Steel 1 m wall asset: %s (%s)" % (_h.package_name, _cls))
            if _cls == "StaticMesh":
                _sm = unreal.load_asset(str(_h.package_name))
                for _slot in (_sm.get_editor_property("static_materials") if _sm else []):
                    _mi = _slot.get_editor_property("material_interface")
                    log("    slot %s: %s" % (_slot.get_editor_property("material_slot_name"), _mi.get_path_name() if _mi else None))
                    if _mi and not steel_low_mat and "steel" in _mi.get_name().lower():
                        steel_low_mat = _mi
                        log("Fence wall steel 1 m uses the game's 1 m steel wall material " + _mi.get_path_name())
except Exception as e:
    log("  ! game 1 m steel wall: %s" % e)
try:
    _reg = unreal.AssetRegistryHelpers.get_asset_registry()
    _hits = _reg.get_assets(unreal.ARFilter(package_paths=["/Game/FactoryGame/Buildable/Building/Wall/SteelWallSet"], recursive_paths=True))
    _cands = sorted(str(h.package_name) for h in _hits if "8x1" in str(h.asset_name) and str(h.asset_name).startswith("MI_"))
    log("Steel 1 m wall material candidates: %s" % (", ".join(_cands) or "none"))
    for _c in ([] if steel_low_mat else _cands):
        steel_low_mat = unreal.load_asset(_c)
        if steel_low_mat:
            log("Fence wall steel 1 m uses " + _c)
            break
except Exception as e:
    log("  ! steel 1 m wall material: %s" % e)

# Fence wall looks for the customizer's Material tab: concrete, FICSIT, steel (switched in place).
wall_looks = [game_wall_mat or fwall, game_wall_mats.get("ficsit") or game_wall_mat or fwall,
              game_wall_mats.get("steel") or game_wall_mat or fwall]
# The 1 m walls: the same, with the game's 1 m steel material.
wall_looks_low = [wall_looks[0], wall_looks[1], steel_low_mat or wall_looks[2]]

# --- Road looks for the Material tab: concrete blocks (pavers) and cyberpunk -------------------
def cpd_param(mat, name, index, default, x, y):
    p = node(mat, unreal.MaterialExpressionVectorParameter, x, y,
             parameter_name=name, default_value=default)
    p.set_editor_property("use_custom_primitive_data", True)
    p.set_editor_property("primitive_data_index", index)
    return p


def lane_masks(mat, x, y):
    """(mid, side) lane-marking masks from the mesh UVs, same as the asphalt."""
    u1 = full_uv1(mat, x - 300, y)
    u2 = node(mat, unreal.MaterialExpressionTextureCoordinate, x, y + 100, coordinate_index=2)
    u3 = node(mat, unreal.MaterialExpressionTextureCoordinate, x, y + 200, coordinate_index=3)
    m = custom(mat, MARKINGS_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV1", "UV2", "UV3", "DS"], x + 300, y, "LaneMarkings")
    link(u1, "", m, "UV1")
    link(u2, "", m, "UV2")
    link(u3, "", m, "UV3")
    link(dash_scale(mat, x, y + 300), "", m, "DS")
    mid = node(mat, unreal.MaterialExpressionComponentMask, x + 550, y, r=True, g=False, b=False, a=False)
    side = node(mat, unreal.MaterialExpressionComponentMask, x + 550, y + 100, r=False, g=True, b=False, a=False)
    link(m, "", mid, "")
    link(m, "", side, "")
    return mid, side, u1, u2


# Concrete blocks: running bond, 4 m along x 2 m across, 1.6 cm joints with 4 cm bevels.
# Returns (joint, block hash, height in cm); the height feeds the bump normal.
PAVERS_HLSL = r"""
float2 p = UV2.x > 0.5 ? float2(UV1.y, UV1.x) : WP.xy / 100.0;   // metres along, across
float bl = 4.0; float bw = 2.0;
float row = floor(p.y / bw);
float2 c = float2(p.x + fmod(abs(row), 2.0) * 0.5 * bl, p.y);
float2 cell = float2(c.x / bl, c.y / bw);
float2 f = frac(cell);
float2 d = min(f, 1.0 - f) * float2(bl, bw);
float e = min(d.x, d.y);
float aa = max(max(fwidth(p.x), fwidth(p.y)), 0.002);
float fade = saturate(0.03 / aa);
float joint = (1.0 - smoothstep(0.008, 0.008 + aa, e)) * fade;
float h = frac(sin(dot(floor(cell), float2(12.9898, 78.233))) * 43758.5453);
float height = 1.5 * smoothstep(0.008, 0.05, e) * fade;
return float3(joint, h, height);
"""

# Bump normal from a height field (cm) with screen-space derivatives (world space result).
BUMP_HLSL = r"""
float3 dpx = ddx(WP);
float3 dpy = ddy(WP);
float dbs = ddx(Hgt) * Str;
float dbt = ddy(Hgt) * Str;
float3 R1 = cross(dpy, N);
float3 R2 = cross(N, dpx);
float det = dot(dpx, R1);
float3 grad = sign(det) * (dbs * R1 + dbt * R2);
float3 n = normalize(abs(det) * N - grad);
return normalize(lerp(n, N, saturate(Flat)));
"""

# Cyberpunk circuit board: two layers of 0.5 m / 0.25 m tracks whose sections are staggered per
# track and differ in length (straight, jog up / down, short with a pad, bus, rings), empty patches
# (macro cells), and now and then a chip with legs (16 x 8 m cells). Returns the emboss mask.
CIRCUIT_HLSL = r"""
float2 q = UV2.x > 0.5 ? float2(UV1.y, UV1.x) : WP.xy / 100.0;   // metres along, across
float aa = max(max(fwidth(q.x), fwidth(q.y)), 0.001);
float hw = 0.011;
float soft = 0.004 + aa;
float ln = 0.0;
float rg = 0.0;
for (int layer = 0; layer < 2; layer++)
{
    float S = layer == 0 ? 4.0 : 2.5;
    float R = layer == 0 ? 0.5 : 0.25;
    float2 qq = q + (layer == 0 ? float2(0, 0) : float2(1.3, 0.37));
    float j0 = floor(qq.y / R);
    for (int dj = -1; dj <= 1; dj++)
    {
        float j = j0 + dj;
        float sh = frac(sin(j * 12.9898 + layer * 4.1) * 43758.5453) * S;
        float s = floor((qq.x + sh) / S);
        float x = qq.x + sh - s * S;
        float2 hh = frac(sin(float2(dot(float2(j, s), float2(127.1, 311.7)) + layer * 7.7,
                                    dot(float2(j, s), float2(269.5, 183.3)) + layer * 3.3)) * 43758.5453);
        float hj = hh.x; float h2 = hh.y;
        float dens = frac(sin(dot(floor(float2(qq.x / (S * 3.0), qq.y / (R * 8.0))), float2(41.3, 17.9)) + layer) * 43758.5453);
        if (dens < 0.2) continue;
        float2 P = float2(x, qq.y - (j + 0.5) * R);
        float2 A[3]; float2 B[3];
        for (int k = 0; k < 3; k++) { A[k] = float2(100, 100); B[k] = float2(100, 100); }
        if (hj < 0.3)
        {
            A[0] = float2(0, 0); B[0] = float2(S, 0);
            rg = max(rg, 1.0 - smoothstep(hw, hw + soft, abs(length(P - float2(S * (0.25 + 0.5 * h2), 0)) - 0.05)));
        }
        else if (hj < 0.65)
        {
            float jx = S * (0.3 + 0.4 * h2);
            float up = hj < 0.5 ? R : -R;
            A[0] = float2(0, 0);          B[0] = float2(jx - 0.2, 0);
            A[1] = float2(jx - 0.2, 0);   B[1] = float2(jx + 0.2, up);
            A[2] = float2(jx + 0.2, up);  B[2] = float2(S, up);
        }
        else if (hj < 0.8)
        {
            float len = S * (0.3 + 0.5 * h2);
            A[0] = float2(0, 0); B[0] = float2(len, 0);
            rg = max(rg, 1.0 - smoothstep(hw, hw + soft, abs(length(P - float2(len + 0.06, 0)) - 0.05)));
        }
        else if (hj < 0.92)
        {
            A[0] = float2(0, -0.12); B[0] = float2(S, -0.12);
            A[1] = float2(0, 0);     B[1] = float2(S * (0.6 + 0.4 * h2), 0);
            A[2] = float2(0, 0.12);  B[2] = float2(S, 0.12);
        }
        else
        {
            float lr = length(P - float2(S * 0.5, 0));
            rg = max(rg, 1.0 - smoothstep(hw, hw + soft, abs(lr - 0.07)));
            rg = max(rg, 1.0 - smoothstep(hw, hw + soft, abs(lr - 0.03)));
        }
        for (int m = 0; m < 3; m++)
        {
            float2 pa = P - A[m]; float2 ba = B[m] - A[m];
            float t = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-5));
            ln = max(ln, 1.0 - smoothstep(hw, hw + soft, length(pa - ba * t)));
        }
    }
}
float2 C = float2(16.0, 8.0);
float2 cc = floor(q / C);
float hc = frac(sin(dot(cc, float2(91.7, 33.1))) * 43758.5453);
float hc2 = frac(sin(dot(cc, float2(17.3, 71.9))) * 43758.5453);
float chip = 0.0;
float clear = 1.0;
if (hc < 0.4)
{
    float2 c = (cc + float2(0.25 + 0.5 * hc2, 0.25 + 0.5 * frac(hc * 7.3))) * C;
    float2 hs = float2(0.9 + 0.8 * hc2, 0.6 + 0.3 * hc);
    float2 b = abs(q - c) - hs;
    float sd = length(max(b, 0.0)) + min(max(b.x, b.y), 0.0);
    float outline = 1.0 - smoothstep(hw, hw + soft, abs(sd));
    float lx = abs(frac((q.x - c.x) / 0.3 + 0.5) - 0.5) * 0.3;
    float ly = abs(frac((q.y - c.y) / 0.3 + 0.5) - 0.5) * 0.3;
    float legY = (b.y > 0 && b.y < 0.3 && b.x < -0.1) ? 1.0 - smoothstep(0.02, 0.02 + soft, lx) : 0.0;
    float legX = (b.x > 0 && b.x < 0.3 && b.y < -0.1) ? 1.0 - smoothstep(0.02, 0.02 + soft, ly) : 0.0;
    float dotm = 1.0 - smoothstep(0.04, 0.04 + soft, length(q - (c - hs + 0.18)));
    chip = max(max(outline, dotm), max(legY, legX));
    clear = smoothstep(0.30, 0.45, sd);
}
float m = max(max(ln, rg) * clear, chip);
return saturate(m) * saturate(0.03 / aa);
"""


def lines_on(mat, base, mid, side, primary, secondary, x, y):
    with_sides = node(mat, unreal.MaterialExpressionLinearInterpolate, x, y)
    link(base, "", with_sides, "A")
    link(secondary, "", with_sides, "B")
    link(side, "", with_sides, "Alpha")
    col = node(mat, unreal.MaterialExpressionLinearInterpolate, x + 150, y)
    link(with_sides, "", col, "A")
    link(primary, "", col, "B")
    link(mid, "", col, "Alpha")
    return col


# Concrete blocks.
pavers = new_material("M_RoadPavers")
p_uv1 = full_uv1(pavers, -1300, 600)
p_uv2 = node(pavers, unreal.MaterialExpressionTextureCoordinate, -1100, 700, coordinate_index=2)
p_wp = node(pavers, unreal.MaterialExpressionWorldPosition, -1100, 800)
pv = custom(pavers, PAVERS_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["UV1", "UV2", "WP"], -800, 650, "Pavers")
link(p_uv1, "", pv, "UV1")
link(p_uv2, "", pv, "UV2")
link(p_wp, "", pv, "WP")
joint_m = node(pavers, unreal.MaterialExpressionComponentMask, -550, 650, r=True, g=False, b=False, a=False)
hash_m = node(pavers, unreal.MaterialExpressionComponentMask, -550, 750, r=False, g=True, b=False, a=False)
link(pv, "", joint_m, "")
link(pv, "", hash_m, "")
if tex_c:
    p_base = atlas_sample(pavers, tex_c, RECT_BOTTOM_LEFT, False, -700, -300, (p_uv1, p_uv2))
else:
    p_base = noise_blend(pavers, (0.32, 0.31, 0.29), (0.45, 0.44, 0.42), 0.02, 0)
# Per-block tint 0.8 .. 1.1, joints darker.
tint = node(pavers, unreal.MaterialExpressionLinearInterpolate, -350, 200)
link(const(pavers, 0.8, -550, 150), "", tint, "A")
link(const(pavers, 1.1, -550, 220), "", tint, "B")
link(hash_m, "", tint, "Alpha")
tinted = node(pavers, unreal.MaterialExpressionMultiply, -200, 150)
link(p_base, "", tinted, "A")
link(tint, "", tinted, "B")
jd = node(pavers, unreal.MaterialExpressionLinearInterpolate, -50, 150)
link(tinted, "", jd, "A")
link(color(pavers, 0.03, 0.03, 0.03, -300, 300), "", jd, "B")
link(joint_m, "", jd, "Alpha")
pm, ps, _, _ = lane_masks(pavers, -1100, 1000)
p_primary = cpd_param(pavers, "MiddleLineColor", 24, unreal.LinearColor(0.8, 0.8, 0.76, 1.0), -600, 1300)
p_secondary = cpd_param(pavers, "SideLineColor", 28, unreal.LinearColor(0.8, 0.8, 0.76, 1.0), -600, 1400)
p_col = lines_on(pavers, jd, pm, ps, p_primary, p_secondary, 100, 150)
MEL.connect_material_property(p_col, "", MP.MP_BASE_COLOR)
p_any = node(pavers, unreal.MaterialExpressionMax, -350, 450)
link(pm, "", p_any, "A")
link(ps, "", p_any, "B")
p_rough = node(pavers, unreal.MaterialExpressionLinearInterpolate, 100, 400)
link(const(pavers, 0.9, -200, 350), "", p_rough, "A")
link(const(pavers, 0.6, -200, 420), "", p_rough, "B")
link(p_any, "", p_rough, "Alpha")
MEL.connect_material_property(p_rough, "", MP.MP_ROUGHNESS)


def bump_normal(mat, height, strength, flat, x, y, low_height=None):
    """World-space bump normal from a height field in cm. low_height: the bump on Low quality from this (cheap)
    height instead (else the plain vertex normal there)."""
    def bump(h, yy, desc):
        b = custom(mat, BUMP_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["Hgt", "WP", "N", "Str", "Flat"], x, yy, desc)
        link(h, "", b, "Hgt")
        link(node(mat, unreal.MaterialExpressionWorldPosition, x - 300, yy + 100), "", b, "WP")
        link(node(mat, unreal.MaterialExpressionVertexNormalWS, x - 300, yy + 200), "", b, "N")
        link(const(mat, strength, x - 300, yy + 300), "", b, "Str")
        if flat is None:
            link(const(mat, 0.0, x - 300, yy + 380), "", b, "Flat")
        else:
            link(flat, "", b, "Flat")
        return b
    bn = bump(height, y, "Bump")
    mat.set_editor_property("tangent_space_normal", False)
    # Low quality (graphics settings): the plain vertex normal, or the bump of the cheap height.
    qs = node(mat, unreal.MaterialExpressionQualitySwitch, x + 300, y)
    link(bn, "", qs, "Default")
    if low_height is not None:
        link(bump(low_height, y + 520, "Bump (Low)"), "", qs, "Low")
    else:
        link(node(mat, unreal.MaterialExpressionVertexNormalWS, x, y + 480), "", qs, "Low")
    MEL.connect_material_property(qs, "", MP.MP_NORMAL)
    return bn


p_height = node(pavers, unreal.MaterialExpressionComponentMask, -550, 850, r=False, g=False, b=True, a=False)
link(pv, "", p_height, "")
bump_normal(pavers, p_height, 1.0, p_any, 300, 900)
holo_fade(pavers)
finish(pavers)
holo_instance(pavers)
log("Concrete pavers")

# Cyberpunk top: matte plastic in the primary colour, circuit grooves, glowing secondary lane lines.
cyber = new_material("M_RoadCyber")
c_uv1 = full_uv1(cyber, -1300, 600)
c_uv2 = node(cyber, unreal.MaterialExpressionTextureCoordinate, -1100, 700, coordinate_index=2)
c_wp = node(cyber, unreal.MaterialExpressionWorldPosition, -1100, 800)
cc = custom(cyber, CIRCUIT_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT1, ["UV1", "UV2", "WP"], -800, 650, "Circuit")
link(c_uv1, "", cc, "UV1")
link(c_uv2, "", cc, "UV2")
link(c_wp, "", cc, "WP")
c_primary = cpd_param(cyber, "MiddleLineColor", 24, unreal.LinearColor(0.32, 0.02, 0.40, 1.0), -600, 1300)
c_secondary = cpd_param(cyber, "SideLineColor", 28, unreal.LinearColor(0.0, 0.85, 1.0, 1.0), -600, 1400)
plastic = node(cyber, unreal.MaterialExpressionMultiply, -350, 100)
link(c_primary, "", plastic, "A")
link(const(cyber, 0.8, -500, 150), "", plastic, "B")
groove = node(cyber, unreal.MaterialExpressionMultiply, -350, 250)
link(c_primary, "", groove, "A")
link(const(cyber, 0.7, -500, 300), "", groove, "B")
c_surface = node(cyber, unreal.MaterialExpressionLinearInterpolate, -150, 150)
link(plastic, "", c_surface, "A")
link(groove, "", c_surface, "B")
faint = node(cyber, unreal.MaterialExpressionMultiply, -300, 330)
link(cc, "", faint, "A")
link(const(cyber, 0.5, -450, 380), "", faint, "B")
link(faint, "", c_surface, "Alpha")
cm, cs, _, _ = lane_masks(cyber, -1100, 1000)
c_col = lines_on(cyber, c_surface, cm, cs, c_secondary, c_secondary, 50, 150)
# Low quality: the same circuit baked into a tiling texture (48 x 16 m, Tools/IconSource/bake_cyber_circuit.py),
# for the grooves' colour and the bump; same metres along / across as the live pattern.
CIRCUIT_LOW_UV_HLSL = r"""
float2 q = UV2.x > 0.5 ? float2(UV1.y, UV1.x) : WP.xy / 100.0;   // metres along, across
return q / float2(48.0, 16.0);
"""
c_low_tex = load_tex("/RoadMaker/Icons/T_RM_CyberCircuit")
if c_low_tex:
    c_low_uv = custom(cyber, CIRCUIT_LOW_UV_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV1", "UV2", "WP"], -800, -350, "Circuit UV (Low)")
    link(c_uv1, "", c_low_uv, "UV1")
    link(c_uv2, "", c_low_uv, "UV2")
    link(c_wp, "", c_low_uv, "WP")
    c_low_s = node(cyber, unreal.MaterialExpressionTextureSample, -550, -350, texture=c_low_tex, sampler_type=sampler_for(c_low_tex))
    link(c_low_uv, "", c_low_s, "UVs")
    c_low = node(cyber, unreal.MaterialExpressionComponentMask, -350, -350, r=True, g=False, b=False, a=False)
    link(c_low_s, "R", c_low, "")
    faint_low = node(cyber, unreal.MaterialExpressionMultiply, -300, -250)
    link(c_low, "", faint_low, "A")
    link(const(cyber, 0.5, -450, -200), "", faint_low, "B")
    c_surface_low = node(cyber, unreal.MaterialExpressionLinearInterpolate, -150, -250)
    link(plastic, "", c_surface_low, "A")
    link(groove, "", c_surface_low, "B")
    link(faint_low, "", c_surface_low, "Alpha")
    c_col_low = lines_on(cyber, c_surface_low, cm, cs, c_secondary, c_secondary, 50, -150)
else:
    log("  ! T_RM_CyberCircuit missing (run create_assets.py first): Low quality cyberpunk stays plain")
    c_low = None
    c_col_low = lines_on(cyber, plastic, cm, cs, c_secondary, c_secondary, 50, -150)
c_qs = node(cyber, unreal.MaterialExpressionQualitySwitch, 300, 150)
link(c_col, "", c_qs, "Default")
link(c_col_low, "", c_qs, "Low")
MEL.connect_material_property(c_qs, "", MP.MP_BASE_COLOR)
c_any = node(cyber, unreal.MaterialExpressionMax, -350, 450)
link(cm, "", c_any, "A")
link(cs, "", c_any, "B")
glow = node(cyber, unreal.MaterialExpressionMultiply, 100, 450)
glow_col = node(cyber, unreal.MaterialExpressionMultiply, 100, 550)
link(c_secondary, "", glow_col, "A")
link(c_any, "", glow_col, "B")
link(glow_col, "", glow, "A")
link(const(cyber, 4.0, -100, 600), "", glow, "B")
MEL.connect_material_property(glow, "", MP.MP_EMISSIVE_COLOR)
c_rough = node(cyber, unreal.MaterialExpressionLinearInterpolate, 100, 700)
link(const(cyber, 0.14, -200, 650), "", c_rough, "A")
link(const(cyber, 0.1, -200, 720), "", c_rough, "B")
link(c_any, "", c_rough, "Alpha")
MEL.connect_material_property(c_rough, "", MP.MP_ROUGHNESS)
# The circuit is carved into the normal map (0.6 cm); flat under the lane lines.
bump_normal(cyber, cc, -0.6, c_any, 300, 1100, low_height=c_low)
holo_fade(cyber)
finish(cyber)
holo_instance(cyber)
log("Cyberpunk road")

# Cyberpunk slab sides: dark plastic in the primary colour.
cyber_body = new_material("M_RoadCyberBody")
cb_primary = cpd_param(cyber_body, "MiddleLineColor", 24, unreal.LinearColor(0.32, 0.02, 0.40, 1.0), -600, 0)
cb_col = node(cyber_body, unreal.MaterialExpressionMultiply, -300, 0)
link(cb_primary, "", cb_col, "A")
link(const(cyber_body, 0.3, -500, 80), "", cb_col, "B")
MEL.connect_material_property(cb_col, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(cyber_body, 0.2, -300, 200), "", MP.MP_ROUGHNESS)
holo_fade(cyber_body)
finish(cyber_body)
holo_instance(cyber_body)
log("Cyberpunk road body")

# --- Boom barrier (1.6.0) ------------------------------------------------------------------------
# Body (the two shells): the cyberpunk road's plastic without the circuit (primary colour x 0.8, glossy), FICSIT orange
# by default.
barrier_body = new_material("M_RM_BarrierBody")
bb_primary = cpd_param(barrier_body, "MiddleLineColor", 24, unreal.LinearColor(0.94, 0.33, 0.06, 1.0), -600, 0)
bb_col = node(barrier_body, unreal.MaterialExpressionMultiply, -300, 0)
link(bb_primary, "", bb_col, "A")
link(const(barrier_body, 0.8, -500, 80), "", bb_col, "B")
MEL.connect_material_property(bb_col, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(barrier_body, 0.14, -300, 200), "", MP.MP_ROUGHNESS)
holo_fade(barrier_body)
finish(barrier_body)
holo_instance(barrier_body)

# Trim: everything else that is not chrome steel, in one material (one draw call). UV0.x says what a vertex is
# (RMBarrierModel.h): 0 dark paint, 1 gunmetal (vent slats), 2 black (depths), 3 status light (custom primitive data 32,
# set in code: green / orange / red), 4 the lens.
BARRIER_TRIM_COLOR_HLSL = r"""
float id = floor(UV.x + 0.5);
if (id > 3.5) return float3(0.006, 0.006, 0.007);
if (id > 2.5) return L.rgb * 0.3;
if (id > 1.5) return float3(0.012, 0.012, 0.013);
if (id > 0.5) return float3(0.27, 0.28, 0.30);
return float3(0.045, 0.048, 0.054);
"""
BARRIER_TRIM_SURFACE_HLSL = r"""
float id = floor(UV.x + 0.5);
if (id > 3.5) return float2(0.06, 0.0);
if (id > 2.5) return float2(0.30, 0.0);
if (id > 1.5) return float2(0.85, 0.0);
if (id > 0.5) return float2(0.36, 1.0);
return float2(0.42, 0.0);
"""
# The lens: a glass dome (sphere radius 16.13 cm: LensSphere in RMBarrierModel.h) with a glowing point 5.5 cm behind it
# and faint rings round it, seen through the glass (the view ray bent by it), so the point moves with the view like a real
# lens. Glows in the secondary paint colour at full brightness (a dark secondary gives its pale tint, black gives white).
# UV1 = cm from the lens' middle: x along the wall (the outward direction turned 90 degrees about up), y up. The barrier
# always stands upright, so the outward direction comes back from the dome's normal.
BARRIER_TRIM_GLOW_HLSL = r"""
float id = floor(UV.x + 0.5);
if (id < 2.5) return float3(0.0, 0.0, 0.0);
if (id < 3.5) return L.rgb * 8.0;
float3 n = normalize(N);
float3 toCam = normalize(C);
float2 q = P / 16.126;
float up = sqrt(saturate(1.0 - dot(q, q)));
float2 side = float2(-n.y, n.x);
float2 outDir = normalize(up * n.xy - q.x * side);
float3 ray = refract(-toCam, n, 1.0 / 1.5);
float t = 5.5 / max(-dot(ray.xy, outDir), 0.2);
float2 hit = P + t * float2(dot(ray.xy, float2(-outDir.y, outDir.x)), ray.z);
float r = length(hit);
float3 s = (S.rgb + 0.004) / (max(S.r, max(S.g, S.b)) + 0.004);
float3 glow = (s * 0.55 + float3(0.45, 0.45, 0.45)) * 14.0 * exp(-r * r / 0.9);
glow += s * (6.4 * exp(-r * r / 5.0) + 0.5 * exp(-r * r / 24.0));
float ring = 0.0;
ring += 0.50 * exp(-(r - 3.3) * (r - 3.3) * 59.0);
ring += 0.41 * exp(-(r - 4.7) * (r - 4.7) * 59.0);
ring += 0.32 * exp(-(r - 6.0) * (r - 6.0) * 59.0);
ring += 0.23 * exp(-(r - 7.2) * (r - 7.2) * 59.0);
glow += (s * 0.8 + 0.05) * ring * 1.6;
float fresnel = 0.04 + 0.96 * pow(1.0 - saturate(dot(n, toCam)), 5.0);
return r > 8.2 ? float3(0.0, 0.0, 0.0) : glow * (1.0 - fresnel);
"""
barrier_light = new_material("M_RM_BarrierLight")
bl_uv = node(barrier_light, unreal.MaterialExpressionTextureCoordinate, -1000, 0, coordinate_index=0)
bl_uv1 = node(barrier_light, unreal.MaterialExpressionTextureCoordinate, -1000, 100, coordinate_index=1)
bl_col = cpd_param(barrier_light, "LightColor", 32, unreal.LinearColor(1.0, 0.32, 0.0, 1.0), -1000, 200)
bl_second = cpd_param(barrier_light, "SideLineColor", 28, unreal.LinearColor(0.1, 0.12, 0.16, 1.0), -1000, 400)
bl_base = custom(barrier_light, BARRIER_TRIM_COLOR_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["UV", "L"], -600, 0, "TrimColor")
link(bl_uv, "", bl_base, "UV")
link(bl_col, "", bl_base, "L")
MEL.connect_material_property(bl_base, "", MP.MP_BASE_COLOR)
bl_surf = custom(barrier_light, BARRIER_TRIM_SURFACE_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT2, ["UV"], -600, 200, "TrimSurface")
link(bl_uv, "", bl_surf, "UV")
bl_rough = node(barrier_light, unreal.MaterialExpressionComponentMask, -300, 200, r=True, g=False, b=False, a=False)
link(bl_surf, "", bl_rough, "")
bl_metal = node(barrier_light, unreal.MaterialExpressionComponentMask, -300, 300, r=False, g=True, b=False, a=False)
link(bl_surf, "", bl_metal, "")
MEL.connect_material_property(bl_rough, "", MP.MP_ROUGHNESS)
MEL.connect_material_property(bl_metal, "", MP.MP_METALLIC)
bl_glow = custom(barrier_light, BARRIER_TRIM_GLOW_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT3, ["UV", "P", "L", "S", "N", "C"], -600, 500, "TrimGlow")
link(bl_uv, "", bl_glow, "UV")
link(bl_uv1, "", bl_glow, "P")
link(bl_col, "", bl_glow, "L")
link(bl_second, "", bl_glow, "S")
link(node(barrier_light, unreal.MaterialExpressionVertexNormalWS, -1000, 600), "", bl_glow, "N")
link(node(barrier_light, unreal.MaterialExpressionCameraVectorWS, -1000, 700), "", bl_glow, "C")
MEL.connect_material_property(bl_glow, "", MP.MP_EMISSIVE_COLOR)
holo_fade(barrier_light)
finish(barrier_light)
holo_instance(barrier_light)

# Arm: a translucent, unlit hologram. Red and white stripes along UV0.x (one of each per 1.0, soft edges between
# them), brighter and more solid towards the long edges (UV0.y 0..1 across each face), a faint scan line moving
# along it.
BARRIER_HOLO_HLSL = r"""
float s = frac(UV.x);
float w = smoothstep(0.40, 0.50, s) - smoothstep(0.90, 1.00, s);   // 0 red, 1 white
float3 red = float3(1.0, 0.04, 0.03);
float3 white = float3(1.0, 0.92, 0.92);
float e = abs(UV.y * 2.0 - 1.0);
float edge = e * e * e * e;
float scan = 0.5 + 0.5 * sin((UV.x * 2.0 - Tm * 0.8) * 6.2831853);
float3 c = lerp(red, white, w) * (1.6 + 2.4 * edge + 0.4 * scan * scan);
float a = saturate(0.42 + 0.4 * edge + 0.08 * scan);
return float4(c, a);
"""
barrier_holo = new_material("M_RM_BarrierHolo")
barrier_holo.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
barrier_holo.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
barrier_holo.set_editor_property("two_sided", True)
bh_uv = node(barrier_holo, unreal.MaterialExpressionTextureCoordinate, -1000, 0, coordinate_index=0)
bh_time = node(barrier_holo, unreal.MaterialExpressionTime, -1000, 150)
bh = custom(barrier_holo, BARRIER_HOLO_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT4, ["UV", "Tm"], -700, 0, "BarrierHolo")
link(bh_uv, "", bh, "UV")
link(bh_time, "", bh, "Tm")
bh_rgb = node(barrier_holo, unreal.MaterialExpressionComponentMask, -400, 0, r=True, g=True, b=True, a=False)
link(bh, "", bh_rgb, "")
bh_a = node(barrier_holo, unreal.MaterialExpressionComponentMask, -400, 150, r=False, g=False, b=False, a=True)
link(bh, "", bh_a, "")
MEL.connect_material_property(bh_rgb, "", MP.MP_EMISSIVE_COLOR)
MEL.connect_material_property(bh_a, "", MP.MP_OPACITY)
finish(barrier_holo)
log("Boom barrier body, trim (lights, lens, vent) and hologram arm")

# --- Lane markings (arrows, numbers): flat paint in the road's line colour -----------------------
# Plain: matte paint in the primary colour (the dashed middle lines' colour), like the asphalt's lines.
marking = new_material("M_RoadMarking")
mk_primary = cpd_param(marking, "MiddleLineColor", 24, unreal.LinearColor(0.8, 0.8, 0.76, 1.0), -600, 0)
MEL.connect_material_property(mk_primary, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(marking, 0.75, -300, 120), "", MP.MP_ROUGHNESS)
finish(marking)
log("Lane marking paint")

# Cyberpunk: exactly the cyberpunk road's line formula (base = secondary colour, emissive = secondary x 4), so a
# marking painted with the road's swatch glows exactly like its lines. Custom colours can hold values outside
# 0..1 (even negative ones, e.g. (-20, 5, -18.75) glows a saturated green); they are used as they are.
marking_cyber = new_material("M_RoadMarkingCyber")
mc_secondary = cpd_param(marking_cyber, "SideLineColor", 28, unreal.LinearColor(0.0, 0.85, 1.0, 1.0), -600, 0)
MEL.connect_material_property(mc_secondary, "", MP.MP_BASE_COLOR)
mc_glow = node(marking_cyber, unreal.MaterialExpressionMultiply, -300, 100)
link(mc_secondary, "", mc_glow, "A")
link(const(marking_cyber, 4.0, -450, 160), "", mc_glow, "B")
MEL.connect_material_property(mc_glow, "", MP.MP_EMISSIVE_COLOR)
MEL.connect_material_property(const(marking_cyber, 0.1, -300, 260), "", MP.MP_ROUGHNESS)
finish(marking_cyber)
log("Cyberpunk lane marking")

# Vehicle markings: the same paint on one quad, cut out by the vehicle's map icon. The game's icon is set on the
# texture parameter "Icon" at run time (ARMBuildableMarking::GetPaintMaterial); the default is a white square.
# Mask from red x alpha, so it works for a white glyph on transparency and for a white glyph on black.
def icon_mask(mat):
    tp = node(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 400)
    tp.set_editor_property("parameter_name", "Icon")
    try:
        white = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
        if white:
            tp.set_editor_property("texture", white)
            tp.set_editor_property("sampler_type", sampler_for(white))
    except Exception as e:
        log("  ! icon default texture: %s" % e)
    try:
        tp.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS)
    except Exception as e:
        log("  ! icon sampler source: %s" % e)
    # Sharp but smooth edge: a ramp one screen pixel wide around half the icon's value (the icons are small,
    # magnified a lot), then the engine's dither softens what is left.
    edge = custom(mat, "float m = R * A; float w = max(fwidth(m), 0.0001); return saturate((m - 0.5) / w + 0.5);",
                  unreal.CustomMaterialOutputType.CMOT_FLOAT1, ["R", "A"], -600, 400, "IconEdge")
    link(tp, "R", edge, "R")
    link(tp, "A", edge, "A")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("opacity_mask_clip_value", 0.5)
    try:
        mat.set_editor_property("dither_opacity_mask", True)
    except Exception as e:
        log("  ! dither_opacity_mask: %s" % e)
    MEL.connect_material_property(edge, "", MP.MP_OPACITY_MASK)


marking_icon = new_material("M_RoadMarkingIcon")
mi_primary = cpd_param(marking_icon, "MiddleLineColor", 24, unreal.LinearColor(0.8, 0.8, 0.76, 1.0), -600, 0)
MEL.connect_material_property(mi_primary, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(marking_icon, 0.75, -300, 120), "", MP.MP_ROUGHNESS)
icon_mask(marking_icon)
finish(marking_icon)
log("Vehicle icon marking paint")

marking_icon_cyber = new_material("M_RoadMarkingIconCyber")
mic_secondary = cpd_param(marking_icon_cyber, "SideLineColor", 28, unreal.LinearColor(0.0, 0.85, 1.0, 1.0), -600, 0)
MEL.connect_material_property(mic_secondary, "", MP.MP_BASE_COLOR)
mic_glow = node(marking_icon_cyber, unreal.MaterialExpressionMultiply, -300, 100)
link(mic_secondary, "", mic_glow, "A")
link(const(marking_icon_cyber, 4.0, -450, 160), "", mic_glow, "B")
MEL.connect_material_property(mic_glow, "", MP.MP_EMISSIVE_COLOR)
MEL.connect_material_property(const(marking_icon_cyber, 0.1, -300, 260), "", MP.MP_ROUGHNESS)
icon_mask(marking_icon_cyber)
finish(marking_icon_cyber)
log("Cyberpunk vehicle icon marking")

# --- Sign icons: Road Maker's own icons in the game's sign icon picker ---------------------------
# Chevrons for curves, still and scrolling, in the sign editor's backgrounds (square tiles).
# The library's order is the icons' IDs: only ever append.
SIGN_ICON_ROOT = "/RoadMaker/Icons"
for old in ("/RoadMaker/Materials/MUI_RM_Sign_ChevronsLeft", "/RoadMaker/Materials/MUI_RM_Sign_ChevronsRight"):  # first try, replaced
    if eal.does_asset_exist(old):
        eal.delete_asset(old)


def sign_tex(name):
    try:
        return unreal.load_asset("%s/%s.%s" % (SIGN_ICON_ROOT, name, name))
    except Exception as e:
        log("  ! sign icon texture %s: %s" % (name, e))
        return None


# Sign backgrounds are instances of the game's MM_UI_SignBG (a UI material for the editor) with the same settings the
# placed sign's own material (MM_SignRT) reads: BackgroundType 0 = our texture (1 to 6 are the game's drawn patterns:
# gradients, diagonal lines, checker, wave), FillMode 0 = tiled over the whole sign (1 fit, 2 stretched), one tile =
# TileWidth x TileHeight sign units. Tiled backgrounds scroll on placed signs whatever "Animate" says (MM_SignRT has no
# Animate parameter, only Time); fitted / stretched ones (FICSIT logo, checkmark, gradients) stand still. Ours are
# stretched over the whole sign (FillMode 2), like the gradients.
SIGN_BG_PARENT = "/Game/FactoryGame/Interface/UI/InGame/Signs/SignBackgrounds/MM_UI_SignBG"
SIGN_BG_SETTINGS = {"BackgroundType": 0.0, "FillMode": 2.0, "TileWidth": 200.0, "TileHeight": 200.0, "FitScale": 1.0,
                    "Animate": 0.0, "SignWidth": 200.0, "SignHeight": 200.0}


def sign_background(name, tex):
    parent = eal.load_asset(SIGN_BG_PARENT) if eal.does_asset_exist(SIGN_BG_PARENT) else None
    if not parent:
        log("  ! %s not in the project" % SIGN_BG_PARENT)
        return None
    path = SIGN_ICON_ROOT + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if not mi:
        mi = asset_tools.create_asset(name, SIGN_ICON_ROOT, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    for p, v in SIGN_BG_SETTINGS.items():
        MEL.set_material_instance_scalar_parameter_value(mi, p, v)
    MEL.set_material_instance_texture_parameter_value(mi, "Texture", tex)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi, only_if_is_dirty=False)
    log("Sign background " + name)
    return mi


chev_r = sign_tex("T_RM_Sign_ChevronsRight")
chev_l = sign_tex("T_RM_Sign_ChevronsLeft")
if chev_r and chev_l:
    bg_l = sign_background("MI_RM_SignBG_ChevronsLeft", chev_l)
    bg_r = sign_background("MI_RM_SignBG_ChevronsRight", chev_r)
    for old in ("MI_RM_SignBG_ChevronsLeftAnim", "MI_RM_SignBG_ChevronsRightAnim"):  # no separate animated ones
        if eal.does_asset_exist(SIGN_ICON_ROOT + "/" + old):
            eal.delete_asset(SIGN_ICON_ROOT + "/" + old)
    lib_path = SIGN_ICON_ROOT + "/IL_RoadMaker"
    lib = eal.load_asset(lib_path) if eal.does_asset_exist(lib_path) else None
    if not lib:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.FGIconLibrary)
        lib = asset_tools.create_asset("IL_RoadMaker", SIGN_ICON_ROOT, unreal.FGIconLibrary, factory)
    if lib and bg_l and bg_r:
        # ID = position: never reorder or remove, only append (once released).
        icons = [(bg_l, "Chevrons Left", False), (bg_r, "Chevrons Right", False)]
        unreal.RMIconLibraryTools.set_icons(lib, [i[0] for i in icons], [i[1] for i in icons], [i[2] for i in icons], True)  # True: Backgrounds
        eal.save_loaded_asset(lib, only_if_is_dirty=False)
        log("Sign icon library: %d backgrounds" % len(icons))
    else:
        log("  ! sign icon library not made (library or backgrounds missing)")
else:
    log("  ! sign icon textures missing (run create_assets.py first)")

# --- Sign wall (1.4.0) ------------------------------------------------------------------------
# Body: the grid fence's matte metal. Back: the same metal with the cyberpunk road's circuit grooves (UV1 = metres up /
# along, UV2.x = 1 so the circuit reads them). Front: the design the game draws for the wall's hidden sign, handed over as
# "SignTexture", repeated along the wall (UV1.x = design widths, its fraction), lit like a sign.
sw_metal = new_material("M_RM_SignWallMetal")
MEL.connect_material_property(color(sw_metal, 0.181, 0.181, 0.180, -400, 0), "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(sw_metal, 0.86, -400, 100), "", MP.MP_METALLIC)
MEL.connect_material_property(const(sw_metal, 0.41, -400, 200), "", MP.MP_ROUGHNESS)
finish(sw_metal)
log("Sign wall metal")

sw_back = new_material("M_RM_SignWallBack")
swb = custom(sw_back, CIRCUIT_HLSL, unreal.CustomMaterialOutputType.CMOT_FLOAT1, ["UV1", "UV2", "WP"], -800, 300, "Circuit")
link(node(sw_back, unreal.MaterialExpressionTextureCoordinate, -1100, 200, coordinate_index=1), "", swb, "UV1")
link(node(sw_back, unreal.MaterialExpressionTextureCoordinate, -1100, 300, coordinate_index=2), "", swb, "UV2")
link(node(sw_back, unreal.MaterialExpressionWorldPosition, -1100, 400), "", swb, "WP")
swb_col = node(sw_back, unreal.MaterialExpressionLinearInterpolate, -300, 0)
link(color(sw_back, 0.181, 0.181, 0.180, -600, -50), "", swb_col, "A")
link(color(sw_back, 0.10, 0.10, 0.10, -600, 50), "", swb_col, "B")
link(swb, "", swb_col, "Alpha")
MEL.connect_material_property(swb_col, "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(sw_back, 0.86, -400, 150), "", MP.MP_METALLIC)
MEL.connect_material_property(const(sw_back, 0.41, -400, 220), "", MP.MP_ROUGHNESS)
bump_normal(sw_back, swb, -0.6, None, 300, 500)
finish(sw_back)
log("Sign wall back (circuit)")

sw_front = new_material("M_RM_SignWallFront")  # until the hidden sign has its design material: a dark sign face
MEL.connect_material_property(color(sw_front, 0.02, 0.02, 0.02, -400, 0), "", MP.MP_BASE_COLOR)
MEL.connect_material_property(const(sw_front, 0.5, -400, 100), "", MP.MP_ROUGHNESS)
finish(sw_front)
log("Sign wall front (design)")

# --- Map roads (GPU, 1.4.0) ---------------------------------------------------------------------
# UI material for RMMapLayer: each road piece (~4 m) is one instance record (float4) of a Slate instance buffer,
# drawn as a quad. Record: x, y = centre in map units (0..1024); z = angle (10 bits, 1/1024 turn) * 16384 +
# half length (7 bits, 5 cm) * 128 + half width (7 bits, 25 cm); w = style * 65536 + dash phase * 256 + flags.
# Style = row index into the Palette texture (256 x 4: row 0 fill, 1 side lines, 2 lane dividers). Dash phase =
# metres along the road at the piece centre, mod 9, in 1/256 steps. Flags: 1 side lines, 2 continuous dividers,
# 4..16 lanes (3 bits), 32 walking path, 64 two foundations wide or more.
# The window transform rides on the quad's vertices (TexCoord0 = pixels per map, TexCoord1 = window origin,
# TexCoord4 = corner -1..1), so panning and zooming touch no GPU data. Zoom = the map's slider value (x).
# Pixel stage gets: UV0 offset from the centre in pixels (along, across), UV1 half size in pixels,
# UV2 (style, flags), UV3 (dash phase in metres, pixels per metre).
# Zoom levels (slider): walking paths from 1.5x; side lines on 2-wide and up always, on walking paths from 3x, never on 1-wide;
# lane dividers from 6x (fading in from 5x).
MAP_DECODE = r"""
float ang = floor(B.x / 16384.0) / 1024.0 * 6.28318531;
float hl = fmod(floor(B.x / 128.0), 128.0) * 0.05;
float hw = fmod(B.x, 128.0) * 0.25;
float flags = fmod(B.y, 256.0);
float path = fmod(floor(flags / 32.0), 2.0);
float ppm = abs(S.x) * UPM / 1024.0;
float vis = path > 0.5 ? saturate((Zoom - 1.3) / 0.2) : 1.0;
float2 h = max(float2(hl, hw) * ppm, float2(0.5, 0.75));
float2 L = C * (h + 1.0) * (vis > 0.0 ? 1.0 : 0.0);
"""
MAP_POSITION = MAP_DECODE + r"""
float cs = cos(ang);
float sn = sin(ang);
float2 P = O + S * (A / 1024.0) + float2(L.x * cs - L.y * sn, L.x * sn + L.y * cs);
return float3(P, 0.0);  // the window position itself (Slate does not add the vertex position)
"""
MAP_LOCAL = MAP_DECODE + "return L;"
MAP_HALF = MAP_DECODE + "return h;"
MAP_COLOURS = "return float2(floor(B.y / 65536.0), fmod(B.y, 256.0));"
MAP_FLAGS = MAP_DECODE + "return float2(fmod(floor(B.y / 256.0), 256.0) / 256.0 * 9.0, ppm);"
MAP_PIXEL = r"""
float style = I.x;
float flags = I.y;
float sideOn = fmod(flags, 2.0);
float cont = fmod(floor(flags / 2.0), 2.0);
float lanes = fmod(floor(flags / 4.0), 8.0);
float path = fmod(floor(flags / 32.0), 2.0);
float wide = fmod(floor(flags / 64.0), 2.0);
float ppm = F.y;
float v0 = (style + 0.5) / 256.0;
float3 fill = Pal.SampleLevel(PalSampler, float2(v0, 0.125), 0.0).rgb;
float3 edge = Pal.SampleLevel(PalSampler, float2(v0, 0.375), 0.0).rgb;
float3 divc = Pal.SampleLevel(PalSampler, float2(v0, 0.625), 0.0).rgb;
float3 c = fill;
// Lane dividers (6x and up): 15 cm lines (at least 1 px), 3 m dash 6 m gap unless continuous.
float divFade = saturate((Zoom - 5.0) / 1.0);
if (lanes > 1.5 && divFade > 0.0)
{
    float a = L.y / max(ppm, 1e-4) + H.y / max(ppm, 1e-4);   // metres from the left edge
    float W = 2.0 * H.y / max(ppm, 1e-4);
    float t = a / W * lanes;
    float k = clamp(round(t), 1.0, lanes - 1.0);
    float dpx = abs(t - k) * W / lanes * ppm;
    float lh = max(0.075 * ppm, 0.5);
    float divLine = saturate(lh + 0.5 - dpx);   // not "line": an HLSL keyword
    float u = F.x + L.x / max(ppm, 1e-4);
    float p = u - floor(u / 9.0) * 9.0;
    float dash = cont > 0.5 ? 1.0 : saturate(min(p, 3.0 - p) * ppm + 0.5);
    c = lerp(c, divc, divLine * dash * divFade);
}
// Side lines just inside the edges: roads 2 wide and up always, walking paths from 3x, 1-wide roads never;
// once the road is wide enough on screen.
float sideFade = wide > 0.5 ? 1.0 : (path > 0.5 ? saturate((Zoom - 2.6) / 0.4) : 0.0);
float lhs = max(1.25 * ppm, 0.75);
if (sideOn > 0.5 && sideFade > 0.0 && H.y > lhs * 3.0)
{
    float d = abs(abs(L.y) - (H.y - lhs));
    c = lerp(c, edge, saturate(lhs + 0.5 - d) * sideFade);
}
// Walking paths from 1.5x.
float vis = path > 0.5 ? saturate((Zoom - 1.3) / 0.2) : 1.0;
// Smooth sides; the ends are cut sharp (pieces overlap their neighbours, a soft end would show a seam).
float cov = saturate(H.y - abs(L.y) + 0.5) * (abs(L.x) <= H.x ? 1.0 : 0.0);
return float4(c, cov * Opacity * vis);
"""

map_mat = new_material("M_RM_MapRoads")
map_mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_UI)
map_mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
map_mat.set_editor_property("num_customized_u_vs", 4)
OutT = unreal.CustomMaterialOutputType


def map_uv(i, y):
    return node(map_mat, unreal.MaterialExpressionTextureCoordinate, -1400, y, coordinate_index=i)


m_s, m_o, m_a, m_b, m_c = map_uv(0, 0), map_uv(1, 100), map_uv(2, 200), map_uv(3, 300), map_uv(4, 400)
m_upm = node(map_mat, unreal.MaterialExpressionScalarParameter, -1400, 500, parameter_name="UnitsPerMetre", default_value=0.0014)
m_opacity = node(map_mat, unreal.MaterialExpressionScalarParameter, -1400, 600, parameter_name="Opacity", default_value=1.0)
m_zoom = node(map_mat, unreal.MaterialExpressionScalarParameter, -1400, 650, parameter_name="Zoom", default_value=1.0)
m_pal = node(map_mat, unreal.MaterialExpressionTextureObjectParameter, -1400, 700, parameter_name="Palette",
             texture=unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))
vs_inputs = {"S": m_s, "O": m_o, "A": m_a, "B": m_b, "C": m_c, "UPM": m_upm, "Zoom": m_zoom}


def map_custom(code, out, inputs, y, desc):
    c = custom(map_mat, code, out, list(inputs.keys()), -900, y, desc)
    for k, v in inputs.items():
        if not MEL.connect_material_expressions(v, "", c, k):
            log("  ! map roads: could not wire %s on %s" % (k, desc))
    return c


m_pos = map_custom(MAP_POSITION, OutT.CMOT_FLOAT3, vs_inputs, 0, "Instance to window position")
m_local = map_custom(MAP_LOCAL, OutT.CMOT_FLOAT2, vs_inputs, 250, "Offset from centre (px)")
m_half = map_custom(MAP_HALF, OutT.CMOT_FLOAT2, vs_inputs, 500, "Half size (px)")
m_cols = map_custom(MAP_COLOURS, OutT.CMOT_FLOAT2, {"B": m_b}, 750, "Colour indices")
m_flags = map_custom(MAP_FLAGS, OutT.CMOT_FLOAT2, vs_inputs, 1000, "Dash phase, pixels per metre")
p_l, p_h, p_i, p_f = map_uv(0, 1300), map_uv(1, 1400), map_uv(2, 1500), map_uv(3, 1600)
m_pix = map_custom(MAP_PIXEL, OutT.CMOT_FLOAT4, {"L": p_l, "H": p_h, "I": p_i, "F": p_f, "Pal": m_pal, "Opacity": m_opacity, "Zoom": m_zoom}, 1300, "Colour and coverage")
m_rgb = node(map_mat, unreal.MaterialExpressionComponentMask, -500, 1300, r=True, g=True, b=True, a=False)
m_alpha = node(map_mat, unreal.MaterialExpressionComponentMask, -500, 1450, r=False, g=False, b=False, a=True)
link(m_pix, "", m_rgb, "")
link(m_pix, "", m_alpha, "")
map_ok = [
    MEL.connect_material_property(m_rgb, "", MP.MP_EMISSIVE_COLOR),
    MEL.connect_material_property(m_alpha, "", MP.MP_OPACITY),
    MEL.connect_material_property(m_pos, "", MP.MP_WORLD_POSITION_OFFSET),
]
try:
    for i, n_ in enumerate((m_local, m_half, m_cols, m_flags)):
        map_ok.append(unreal.RMEditorTools.connect_customized_uv(map_mat, n_, i))
except Exception as e:
    log("  ! map roads: customized UVs: %s" % e)
finish(map_mat)
log("Map roads material %s" % map_ok)


# --- Assign ----------------------------------------------------------------------------------
# Asphalt is the default look; the Material tab looks (concrete, cyberpunk) are index look - 1.
ROAD_LOOKS = {"m_top_material": asphalt, "m_body_material": concrete,
              "m_look_top_materials": [pavers, cyber],
              "m_look_body_materials": [concrete, cyber_body]}
# Roads, walking paths, intersections and gap fills (1.6.0): sides, underside, caps and side slopes in the cement
# blocks (the cement barrier's material and joints, 3 m blocks fitted per piece; UV1 / UV2 set in code), the cyberpunk
# look's in its circuit.
ROAD_SLAB_LOOKS = {"m_top_material": asphalt, "m_body_material": jersey,
                   "m_look_top_materials": [pavers, cyber],
                   "m_look_body_materials": [jersey, cyber]}
MARKING_LOOKS = {"m_marking_material": marking, "m_look_top_materials": [marking, marking_cyber]}
VEHICLE_MARKING_LOOKS = {"m_marking_material": marking_icon, "m_look_top_materials": [marking_icon, marking_icon_cyber]}
ASSIGN = {
    "Build_Road_1x": ROAD_SLAB_LOOKS,
    "Build_Road_2x": ROAD_SLAB_LOOKS,
    "Build_Road_3x": ROAD_SLAB_LOOKS,
    "Build_Road_4x": ROAD_SLAB_LOOKS,
    "Build_RoadIntersection": ROAD_SLAB_LOOKS,
    "Build_RoadFill": ROAD_SLAB_LOOKS,
    "Build_WalkingPath_2m": ROAD_SLAB_LOOKS,
    "Build_WalkingPath_4m": ROAD_SLAB_LOOKS,
    "Build_SignGantry": {"m_main_material": steel},
    "Build_Tunnel": {"m_shell_material": pavers},  # the walking path's concrete blocks, turned 90 degrees (UV1 in code)
    "Build_BoomBarrier": {"m_post_material": post_mat or steel, "m_body_material": barrier_body,
                          "m_light_material": barrier_light, "m_holo_material": barrier_holo},
    "Build_LaneArrow": MARKING_LOOKS,
    "Build_LaneNumber": MARKING_LOOKS,
    "Build_LaneVehicle": VEHICLE_MARKING_LOOKS,
    "Build_LaneText": VEHICLE_MARKING_LOOKS,  # the icon paint with the glyph texture (1.5.0)
    "Build_Fence_GuardRail": {"m_main_material": game_beam_mat or steel, "m_panel_material": post_mat or steel},
    "Build_Fence_Jersey": {"m_main_material": jersey},
    "Build_Fence_Grid": {"m_main_material": post_mat or steel, "m_panel_material": grid},
    "Build_Fence_GridTall": {"m_main_material": post_mat or steel, "m_panel_material": grid},
    "Build_FenceWall_Concrete": {"m_main_material": game_wall_mat or fwall, "m_wall_look_materials": wall_looks},
    "Build_FenceWall_Ficsit": {"m_main_material": game_wall_mats.get("ficsit") or game_wall_mat or fwall, "m_wall_look_materials": wall_looks},
    "Build_FenceWall_Sign": {"m_main_material": sw_metal, "m_panel_material": sw_back, "m_front_material": sw_front},
    "Build_FenceWall_SignLow": {"m_main_material": sw_metal, "m_panel_material": sw_back, "m_front_material": sw_front},
    "Build_FenceWall_Steel": {"m_main_material": game_wall_mats.get("steel") or game_wall_mat or fwall, "m_wall_look_materials": wall_looks},
    # 1 m walls (1.5.0): the same game materials; their own texture layout is set in code.
    "Build_FenceWall_ConcreteLow": {"m_main_material": game_wall_mat or fwall, "m_wall_look_materials": wall_looks_low},
    "Build_FenceWall_FicsitLow": {"m_main_material": game_wall_mats.get("ficsit") or game_wall_mat or fwall, "m_wall_look_materials": wall_looks_low},
    "Build_FenceWall_SteelLow": {"m_main_material": wall_looks_low[2], "m_wall_look_materials": wall_looks_low},
}
for name, props in ASSIGN.items():
    bp = load_bp(name)
    if not bp:
        log("  ! missing /RoadMaker/Buildables/" + name)
        continue
    d = unreal.get_default_object(bp.generated_class())
    for k, m in props.items():
        try:
            d.set_editor_property(k, m)
        except Exception as e:
            log("  ! %s.%s: %s" % (name, k, e))
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)
    log("Assigned materials to " + name)

for path in ("/RoadMaker/Holograms/Holo_Intersection.Holo_Intersection", "/RoadMaker/Holograms/Holo_Intersection"):
    try:
        holo = unreal.load_asset(path)
    except Exception:
        holo = None
    if holo:
        try:
            unreal.get_default_object(holo.generated_class()).set_editor_property("m_overlay_material", overlay)
            unreal.BlueprintEditorLibrary.compile_blueprint(holo)
            eal.save_loaded_asset(holo, only_if_is_dirty=False)
            log("Assigned overlay material to Holo_Intersection")
        except Exception as e:
            log("  ! Holo_Intersection overlay: %s" % e)
        break
else:
    log("  ! missing Holo_Intersection")

log("DONE")
_log.close()
