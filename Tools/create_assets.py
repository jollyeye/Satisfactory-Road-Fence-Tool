# Road Maker: creates every Blueprint asset the mod needs.
# Run inside the editor: UnrealEditor-Cmd.exe <uproject> -run=pythonscript -script=<this file>
# Safe to re-run: existing assets are loaded and updated, not duplicated.
import unreal

LOG_PATH = r"D:\SFMods\assets-log.txt"
_log = open(LOG_PATH, "w", encoding="utf-8")


def log(msg):
    _log.write(msg + "\n")
    _log.flush()
    unreal.log("[RoadMaker] " + msg)


ROOT = "/RoadMaker"
asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
registry = unreal.AssetRegistryHelpers.get_asset_registry()
# Without the editor window the registry may not have scanned the mod folder yet.
registry.scan_paths_synchronous(["/RoadMaker", "/Game/FactoryGame"], True)

# ---------------------------------------------------------------------------------------------
# Finding game assets and classes
# ---------------------------------------------------------------------------------------------
_game_assets = None


def game_assets():
    global _game_assets
    if _game_assets is None:
        f = unreal.ARFilter(package_paths=["/Game/FactoryGame"], recursive_paths=True)
        _game_assets = registry.get_assets(f)
        log("Indexed %d game assets" % len(_game_assets))
    return _game_assets


def find_game_asset(name, contains=False):
    """Find a game asset by exact (case-insensitive) name, or by substring."""
    low = name.lower()
    hits = []
    for a in game_assets():
        n = str(a.asset_name).lower()
        if n == low or (contains and low in n):
            hits.append(a)
    return hits


def load_game_class(name):
    """Blueprint generated class for a game asset name like 'Desc_Cement'."""
    for a in find_game_asset(name):
        obj = a.get_asset()
        if isinstance(obj, unreal.Blueprint):
            return obj.generated_class()
        path = str(a.package_name) + "." + str(a.asset_name) + "_C"
        cls = unreal.load_class(None, path)
        if cls:
            return cls
    log("  ! game class not found: " + name)
    return None


def native_class(*names):
    for n in names:
        cls = getattr(unreal, n, None)
        if cls is not None:
            return cls
    log("  ! native class not found: " + "/".join(names))
    return None


# ---------------------------------------------------------------------------------------------
# Blueprint helpers
# ---------------------------------------------------------------------------------------------
def make_bp(folder, name, parent):
    path = "%s/%s/%s" % (ROOT, folder, name) if folder else "%s/%s" % (ROOT, name)
    try:
        bp = unreal.load_asset("%s.%s" % (path, name))
    except Exception:
        bp = None
    if bp:
        log("Updating " + path)
    else:
        factory = unreal.BlueprintFactory()
        factory.set_editor_property("parent_class", parent)
        pkg = path.rsplit("/", 1)[0]
        bp = asset_tools.create_asset(name, pkg, None, factory)
        log("Created " + path)
    return bp


def cdo(bp):
    return unreal.get_default_object(bp.generated_class())


def setp(obj, value, *names):
    """Set the first property name that exists. Logs what happened."""
    for n in names:
        try:
            obj.set_editor_property(n, value)
            return True
        except Exception:
            continue
    log("  ! could not set " + "/".join(names))
    return False


def getp(obj, *names):
    for n in names:
        try:
            return obj.get_editor_property(n)
        except Exception:
            continue
    return None


def finish(bp):
    try:
        unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    except Exception as e:
        log("  ! compile failed: %s" % e)
    eal.save_loaded_asset(bp, only_if_is_dirty=False)


def item_amount(cls, amount):
    ia = unreal.ItemAmount()
    setp(ia, cls, "item_class", "ItemClass")
    setp(ia, amount, "amount", "Amount")
    return ia


# Every text players read goes into one string table (/RoadMaker/Text/ST_RoadMaker) under a fixed
# key, so the translation gather finds it (plain Python texts have no key and are skipped) and a
# translation keeps working from build to build. Same key = same text everywhere (building, its
# descriptor and its recipe share the name).
_string_table = None


def string_table():
    global _string_table
    if _string_table is None:
        path = ROOT + "/Text/ST_RoadMaker"
        try:
            if eal.does_asset_exist(path):
                _string_table = unreal.load_asset(path + ".ST_RoadMaker")
            else:
                _string_table = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
                    "ST_RoadMaker", ROOT + "/Text", unreal.StringTable, unreal.StringTableFactory())
                log("  string table created")
        except Exception as e:
            log("  ! string table: %s" % e)
            _string_table = False
    return _string_table or None


def text(s, key=None):
    table = string_table() if key else None
    if table is not None and hasattr(unreal, "RMEditorTools"):
        try:
            return unreal.RMEditorTools.table_text(table, key, s)
        except Exception as e:
            log("  ! table text %s: %s" % (key, e))
    if key:
        log("  ! text without a key (not translatable): " + key)
    return unreal.Text(s) if hasattr(unreal, "Text") else s


# ---------------------------------------------------------------------------------------------
# Look up everything we need from the game
# ---------------------------------------------------------------------------------------------
log("== Looking up game assets ==")
Desc_Cement = load_game_class("Desc_Cement")
Desc_IronPlate = load_game_class("Desc_IronPlate")
Desc_IronRod = load_game_class("Desc_IronRod")
Desc_Wire = load_game_class("Desc_Wire")
BuildGun = load_game_class("BP_BuildGun")
VehiclePathSubCat = load_game_class("SC_VehiclePaths")
VehicleCat = load_game_class("BC_Vehicles")
WallsCat = load_game_class("BC_Walls")
WallsSubCat = load_game_class("SC_Walls")
VanillaConcreteWall = load_game_class("Build_Wall_Concrete_8x4")
VanillaFicsitWall = load_game_class("Build_Wall_8x4_01") or load_game_class("Build_Wall_Orange_8x4_01")
VanillaSteelWall = load_game_class("Build_SteelWall_8x4")
VanillaBeam = load_game_class("Build_Beam_Painted") or load_game_class("Build_Beam")
Desc_SteelBeam = load_game_class("Desc_SteelPlate")
# Sign Wall: costs what the game's Small Billboard (8 x 4 m) does, per 8 m.
Desc_EncasedBeam = load_game_class("Desc_SteelPlateReinforced")
Desc_CopperSheet = load_game_class("Desc_CopperSheet")
Desc_CrystalOscillator = load_game_class("Desc_CrystalOscillator")
Desc_SteelPipe = load_game_class("Desc_SteelPipe") or load_game_class("Desc_Pipe")
if Desc_SteelPipe:
    log("  steel pipe item: " + Desc_SteelPipe.get_name())

UnlockRecipe = load_game_class("BP_UnlockRecipe") or native_class("FGUnlockRecipe")


def game_wall_cost_per_4m(build_class, fallback):
    """Fence walls cost what the game's 8 m wall of that material costs per 8 m (its 4 m and 1 m tall walls
    cost the same): half its recipe per 4 m, rounded up. Found by the recipe whose product is the wall."""
    if build_class:
        desc_name = "Desc_" + build_class.get_name()[len("Build_"):]
        for a in find_game_asset("Recipe_", contains=True):
            n = str(a.asset_name)
            if "Wall" not in n:
                continue
            try:
                rcls = load_game_class(n)
                rd = unreal.get_default_object(rcls) if rcls else None
                prods = getp(rd, "m_product", "mProduct") if rd else None
                if not prods or not any(p.item_class and p.item_class.get_name() == desc_name for p in prods):
                    continue
                ings = getp(rd, "m_ingredients", "mIngredients") or []
                cost = [(i.item_class, (int(i.amount) + 1) // 2) for i in ings if i.item_class and i.amount > 0]
                if cost:
                    log("  %s costs %s per 8 m (%s): %s per 4 m" % (build_class.get_name(), n,
                        ", ".join("%d %s" % (i.amount, i.item_class.get_name()) for i in ings),
                        ", ".join("%d %s" % (c, k.get_name()) for k, c in cost)))
                    return cost
            except Exception as e:
                log("  ! wall cost %s: %s" % (n, e))
    log("  ! game wall recipe not found for %s, fallback cost" % (build_class.get_name() if build_class else "?"))
    return fallback


log("== Fence wall costs from the game's walls ==")
COST_CONCRETE_WALL = game_wall_cost_per_4m(VanillaConcreteWall, [(Desc_Cement, 2)])
COST_FICSIT_WALL = game_wall_cost_per_4m(VanillaFicsitWall, [(Desc_IronPlate, 1)])
COST_STEEL_WALL = game_wall_cost_per_4m(VanillaSteelWall, [(Desc_SteelBeam, 1)])

# Icons: borrow a foundation icon for roads and the intersection, a railing icon for fences.
def icons_from(names):
    for n in names:
        cls = load_game_class(n)
        if cls:
            d = unreal.get_default_object(cls)
            small = getp(d, "m_small_icon", "mSmallIcon")
            big = getp(d, "m_persistent_big_icon", "mPersistentBigIcon")
            if small or big:
                log("  icons from " + n)
                return small, big
    return None, None


road_icons = icons_from(["Desc_Foundation_8x2_01", "Desc_Foundation_8x4_01", "Desc_Foundation_8x1_01"])
beam_icons = icons_from(["Desc_Beam_Painted", "Desc_Beam"])
VanillaBeamDesc = load_game_class("Desc_Beam_Painted") or load_game_class("Desc_Beam")


def game_recipe_cost(desc_class, fallback):
    """The ingredients of the game recipe whose product is desc_class (one unit), else fallback."""
    if desc_class:
        desc_name = desc_class.get_name()
        for a in find_game_asset("Recipe_", contains=True):
            n = str(a.asset_name)
            if "Beam" not in n:
                continue
            try:
                rcls = load_game_class(n)
                rd = unreal.get_default_object(rcls) if rcls else None
                prods = getp(rd, "m_product", "mProduct") if rd else None
                if not prods or not any(p.item_class and p.item_class.get_name() == desc_name for p in prods):
                    continue
                ings = getp(rd, "m_ingredients", "mIngredients") or []
                cost = [(i.item_class, int(i.amount)) for i in ings if i.item_class and i.amount > 0]
                if cost:
                    log("  %s is made by %s: %s" % (desc_name, n, ", ".join("%d %s" % (c, k.get_name()) for k, c in cost)))
                    return cost
            except Exception as e:
                log("  ! recipe %s: %s" % (n, e))
    log("  ! game recipe not found for %s, fallback cost" % (desc_class.get_name() if desc_class else "?"))
    return fallback


# Curved beams cost what the game's beam does per 4 m (its recipe is per 4 m: mLengthPerCost).
COST_PAINTED_BEAM = game_recipe_cost(VanillaBeamDesc, [(Desc_SteelBeam, 1)])


def find_game_h_beam():
    """The game's H-beam (its buildable's asset name is not known for sure: the candidates are logged)."""
    names = sorted(set(str(a.asset_name) for a in find_game_asset("Build_", contains=True)
                       if "beam" in str(a.asset_name).lower()))
    log("  game beam buildables: " + ", ".join(names))
    for n in ("Build_Beam_H", "Build_Beam_Steel", "Build_SteelBeam", "Build_Beam"):
        if n in names:
            return n
    for n in names:
        if not any(x in n for x in ("Painted", "Support", "Connector", "Shelf", "Curved")):
            return n
    return None


def game_desc_for(build_class):
    """The game descriptor whose buildable is build_class."""
    if not build_class:
        return None
    for a in find_game_asset("Desc_", contains=True):
        if "beam" not in str(a.asset_name).lower():
            continue
        dcls = load_game_class(str(a.asset_name))
        dd = unreal.get_default_object(dcls) if dcls else None
        bc = getp(dd, "m_buildable_class", "mBuildableClass") if dd else None
        if bc and bc.get_name() == build_class.get_name():
            log("  %s is built from %s" % (build_class.get_name(), a.asset_name))
            return dcls
    log("  ! no game descriptor found for " + build_class.get_name())
    return None


HBeamName = find_game_h_beam()
VanillaHBeam = load_game_class(HBeamName) if HBeamName else None
VanillaHBeamDesc = game_desc_for(VanillaHBeam)
h_beam_icons = icons_from([VanillaHBeamDesc.get_name()[:-2] if VanillaHBeamDesc.get_name().endswith("_C") else VanillaHBeamDesc.get_name()]
                          if VanillaHBeamDesc else ["Desc_Beam"])
COST_H_BEAM = game_recipe_cost(VanillaHBeamDesc, [(Desc_SteelBeam, 1)])
VanillaCrossBeam = load_game_class("Build_Beam_Cross")
VanillaCrossBeamDesc = game_desc_for(VanillaCrossBeam)
cross_beam_icons = icons_from([VanillaCrossBeamDesc.get_name()[:-2]] if VanillaCrossBeamDesc else ["Desc_Beam"])
COST_CROSS_BEAM = game_recipe_cost(VanillaCrossBeamDesc, [(Desc_SteelBeam, 1)])
VanillaMetalBeam = load_game_class("Build_Beam")
VanillaMetalBeamDesc = game_desc_for(VanillaMetalBeam)
metal_beam_icons = icons_from([VanillaMetalBeamDesc.get_name()[:-2]] if VanillaMetalBeamDesc else ["Desc_Beam"])
COST_METAL_BEAM = game_recipe_cost(VanillaMetalBeamDesc, [(Desc_SteelBeam, 1)])
# More curved beams from the game's beams: tool -> game buildable.
MORE_CURVED_BEAMS = {"CurvedBeam_Concrete": "Build_Beam_Concrete", "CurvedBeam_Cable": "Build_Beam_Cable",
                     "CurvedBeam_CableCluster": "Build_Beam_Cable_Cluster", "CurvedBeam_Shelf": "Build_Beam_Shelf"}
more_beam_info = {}
for _tool, _build in MORE_CURVED_BEAMS.items():
    _cls = load_game_class(_build)
    _desc = game_desc_for(_cls)
    more_beam_info[_tool] = (_cls, _desc, game_recipe_cost(_desc, [(Desc_SteelBeam, 1)]),
                             icons_from([_desc.get_name()[:-2]] if _desc else ["Desc_Beam"]))
# Curved beam tool -> (the game's beam buildable, its descriptor).
BEAM_GAME = {"CurvedBeam_Painted": (VanillaBeam, VanillaBeamDesc), "CurvedBeam_Steel": (VanillaHBeam, VanillaHBeamDesc),
             "CurvedBeam_Cross": (VanillaCrossBeam, VanillaCrossBeamDesc),
             "CurvedBeam_Metal": (VanillaMetalBeam, VanillaMetalBeamDesc)}
BEAM_GAME.update({t: (i[0], i[1]) for t, i in more_beam_info.items()})
fence_icons = icons_from(["Desc_Railing_01", "Desc_ChainLinkFence", "Desc_Barrier_Low_01", "Desc_Foundation_8x1_01"])


def find_material(keywords):
    """Pick a material whose name contains all keywords; log the candidates."""
    hits = []
    for a in game_assets():
        cls = str(a.asset_class_path.asset_name) if hasattr(a, "asset_class_path") else str(a.asset_class)
        if cls not in ("Material", "MaterialInstanceConstant"):
            continue
        n = str(a.asset_name).lower()
        if all(k in n for k in keywords):
            hits.append(a)
    hits.sort(key=lambda a: (0 if str(a.asset_class_path.asset_name) == "MaterialInstanceConstant" else 1, len(str(a.asset_name))))
    log("  materials matching %s: %s" % (keywords, ", ".join(str(h.asset_name) for h in hits[:8]) or "none"))
    return hits[0].get_asset() if hits else None


mat_asphalt = find_material(["asphalt"])
mat_concrete = find_material(["concrete"])
mat_metal = find_material(["metal"]) or find_material(["steel"])
mat_grid = find_material(["fence"]) or find_material(["grate"]) or find_material(["mesh"])

# ---------------------------------------------------------------------------------------------
# Native classes from the mod and the game
# ---------------------------------------------------------------------------------------------
RMRoadHologram = native_class("RMRoadHologram")
RMFenceHologram = native_class("RMFenceHologram")
RMIntersectionHologram = native_class("RMIntersectionHologram")
RMBuildableRoad = native_class("RMBuildableRoad")
RMBuildableFence = native_class("RMBuildableFence")
RMBuildableSignWall = native_class("RMBuildableSignWall")
RMBuildableIntersection = native_class("RMBuildableIntersection")
RMBuildableFill = native_class("RMBuildableFill")
RMFillHologram = native_class("RMFillHologram")
RMRoadCutHologram = native_class("RMRoadCutHologram")
RMRoadAdjustHologram = native_class("RMRoadAdjustHologram")
RMRoadSmoothHologram = native_class("RMRoadSmoothHologram")
RMRoadSlopeHologram = native_class("RMRoadSlopeHologram")
RMRoadStairsHologram = native_class("RMRoadStairsHologram")
RMRoadMergeHologram = native_class("RMRoadMergeHologram")
RMRoadJoinHologram = native_class("RMRoadJoinHologram")
RMFenceJoinHologram = native_class("RMFenceJoinHologram")
RMGantryHologram = native_class("RMGantryHologram")
RMTunnelHologram = native_class("RMTunnelHologram")
RMBuildableTunnel = native_class("RMBuildableTunnel")
RMBuildableGantry = native_class("RMBuildableGantry")
RMBuildableCurvedBeam = native_class("RMBuildableCurvedBeam")
RMCurvedBeamHologram = native_class("RMCurvedBeamHologram")
RMBuildableBarrier = native_class("RMBuildableBarrier")
RMBarrierHologram = native_class("RMBarrierHologram")
RMBuildableMarking = native_class("RMBuildableMarking")
RMMarkingHologram = native_class("RMMarkingHologram")
RMBuildableRoadTool = native_class("RMBuildableRoadTool")
BuildModeDescriptor = native_class("FGHologramBuildModeDescriptor")
BuildingDescriptor = native_class("FGBuildingDescriptor")
Recipe = native_class("FGRecipe")
Schematic = native_class("FGSchematic")
GameWorldModule = native_class("GameWorldModule")

# ---------------------------------------------------------------------------------------------
# Assets
# ---------------------------------------------------------------------------------------------
# ---------------------------------------------------------------------------------------------
# Input: the road limits key (default Left Alt), rebindable in Options > Controls ("Road Maker"),
# shown in the build gun's button hint bar while a road is held (the C++ binds the context then).
# ---------------------------------------------------------------------------------------------
log("== Input ==")


def make_data_asset(folder, name, cls):
    path = "%s/%s/%s" % (ROOT, folder, name)
    try:
        asset = unreal.load_asset("%s.%s" % (path, name))
    except Exception:
        asset = None
    if asset:
        log("Updating " + path)
        return asset
    factory = unreal.DataAssetFactory()
    factory.set_editor_property("data_asset_class", cls)
    asset = asset_tools.create_asset(name, path.rsplit("/", 1)[0], cls, factory)
    log("Created " + path if asset else "  ! could not create " + path)
    return asset


def make_key(name):
    k = unreal.Key()
    setp(k, name, "key_name", "KeyName")
    return k


ia_limits = None
try:
    ia_limits = make_data_asset("Input", "IA_RM_ToggleLimits", unreal.InputAction)
    if ia_limits:
        setp(ia_limits, unreal.InputActionValueType.BOOLEAN, "value_type", "ValueType")
        setp(ia_limits, False, "consume_input", "bConsumeInput")
        setp(ia_limits, text("Toggle Road Limits", "Input.ToggleLimits"), "action_description", "ActionDescription")
        try:
            settings = unreal.new_object(unreal.PlayerMappableKeySettings, outer=ia_limits)
            setp(settings, "RoadMaker_ToggleLimits", "name", "Name")
            setp(settings, text("Toggle Road Limits", "Input.ToggleLimits"), "display_name", "DisplayName")
            setp(settings, text("Road Maker", "Menu.RoadMaker"), "display_category", "DisplayCategory")
            setp(ia_limits, settings, "player_mappable_key_settings", "PlayerMappableKeySettings")
        except Exception as e:
            log("  ! player mappable settings: %s" % e)
        eal.save_loaded_asset(ia_limits, only_if_is_dirty=False)
except Exception as e:
    log("  ! input action failed: %s" % e)

try:
    mc_cls = getattr(unreal, "FGInputMappingContext", None) or unreal.InputMappingContext
    mc_road = make_data_asset("Input", "MC_RM_RoadTools", mc_cls)
    if mc_road and ia_limits:
        try:
            mc_road.unmap_all()
        except Exception as e:
            log("  ! unmap_all: %s" % e)
        mc_road.map_key(ia_limits, make_key("LeftAlt"))
        setp(mc_road, text("Road Maker", "Menu.RoadMaker"), "m_display_name", "mDisplayName")
        setp(mc_road, 10.0, "m_menu_priority", "mMenuPriority")
        log("  mappings: %d" % len(mc_road.get_editor_property("mappings")))
        eal.save_loaded_asset(mc_road, only_if_is_dirty=False)
except Exception as e:
    log("  ! mapping context failed: %s" % e)

log("== Holograms ==")
bm = make_bp("Holograms", "BM_Straight", BuildModeDescriptor)
setp(cdo(bm), text("Straight", "BuildMode.Straight"), "m_display_name", "mDisplayName")
finish(bm)

# Road-only copies of Default and Straight: their names get "(Limits: ON / OFF)" added in game.
bm_road_default = make_bp("Holograms", "BM_RoadDefault", BuildModeDescriptor)
setp(cdo(bm_road_default), text("Default", "BuildMode.Default"), "m_display_name", "mDisplayName")
setp(cdo(bm_road_default), text("Quadratic Bezier curve: the end heads along the line from the start, the mouse wheel turns it.", "BuildMode.Default.Desc"), "m_description", "mDescription")
finish(bm_road_default)

bm_road_straight = make_bp("Holograms", "BM_RoadStraight", BuildModeDescriptor)
setp(cdo(bm_road_straight), text("Straight", "BuildMode.Straight"), "m_display_name", "mDisplayName")
finish(bm_road_straight)

bm_keep = make_bp("Holograms", "BM_KeepAngle", BuildModeDescriptor)
setp(cdo(bm_keep), text("Zoop", "BuildMode.Zoop"), "m_display_name", "mDisplayName")
setp(cdo(bm_keep), text("Straight on out of the start, keeping its direction and slope: level from a foundation edge or a free start, the road's own slope from a road end. Move the aim along the road to set the length; it stops on the longest road allowed.", "BuildMode.Zoop.Desc"), "m_description", "mDescription")
finish(bm_keep)

bm_smooth = make_bp("Holograms", "BM_Smooth", BuildModeDescriptor)
setp(cdo(bm_smooth), text("Smooth quadratic Bezier", "BuildMode.Smooth"), "m_display_name", "mDisplayName")
setp(cdo(bm_smooth), text("Quadratic Bezier curve (like the default mode), and the height eases in and out, matching the slope of the roads it connects. Up to 45 degrees.", "BuildMode.Smooth.Desc"), "m_description", "mDescription")
finish(bm_smooth)

# Long Curve is no longer a build mode: the road limits toggle (Alt) does it in every mode.

holo_road = make_bp("Holograms", "Holo_Road", RMRoadHologram)
setp(cdo(holo_road), bm_road_straight.generated_class(), "m_build_mode_straight", "mBuildModeStraight")
setp(cdo(holo_road), bm_road_default.generated_class(), "m_build_mode_road_default", "mBuildModeRoadDefault")
setp(cdo(holo_road), bm_smooth.generated_class(), "m_build_mode_smooth", "mBuildModeSmooth")
setp(cdo(holo_road), bm_keep.generated_class(), "m_build_mode_keep_angle", "mBuildModeKeepAngle")
setp(cdo(holo_road), None, "m_build_mode_long", "mBuildModeLong")
finish(holo_road)

holo_fence = make_bp("Holograms", "Holo_Fence", RMFenceHologram)
setp(cdo(holo_fence), bm.generated_class(), "m_build_mode_straight", "mBuildModeStraight")
finish(holo_fence)

holo_x = make_bp("Holograms", "Holo_Intersection", RMIntersectionHologram)
finish(holo_x)

holo_fill = make_bp("Holograms", "Holo_RoadFill", RMFillHologram)
finish(holo_fill)

bm_cut_fences = make_bp("Holograms", "BM_CutWithFences", BuildModeDescriptor)
setp(cdo(bm_cut_fences), text("Cut also fences", "BuildMode.CutFences"), "m_display_name", "mDisplayName")
setp(cdo(bm_cut_fences), text("Also cuts this road's fences at the same place: road fences standing on it and fence walls on its edges (stacked walls too). Other roads and their fences are left alone. Train tracks and vehicle paths on the road are always cut.", "BuildMode.CutFences.Desc"), "m_description", "mDescription")
finish(bm_cut_fences)

# Road Mode for blueprints holding a Road Maker road (RMRoadTemplate.cpp adds it to the game's blueprint hologram).
bm_road_mode = make_bp("Holograms", "BM_RoadMode", BuildModeDescriptor)
setp(cdo(bm_road_mode), text("Road Mode", "BuildMode.RoadMode"), "m_display_name", "mDisplayName")
setp(cdo(bm_road_mode), text("Builds this blueprint's road along a road you draw (start, end, curves, like the road tool), with the blueprint's fences, fence walls and walking paths beside it all the way.", "BuildMode.RoadMode.Desc"), "m_description", "mDescription")
finish(bm_road_mode)

holo_cut = make_bp("Holograms", "Holo_RoadCut", RMRoadCutHologram)
setp(cdo(holo_cut), bm_cut_fences.generated_class(), "m_build_mode_with_fences", "mBuildModeWithFences")
finish(holo_cut)

holo_split = make_bp("Holograms", "Holo_RoadSplit", RMRoadCutHologram)
setp(cdo(holo_split), True, "m_split_tool", "mSplitTool")
finish(holo_split)

holo_merge = make_bp("Holograms", "Holo_RoadMerge", RMRoadMergeHologram)
finish(holo_merge)

holo_join = make_bp("Holograms", "Holo_RoadJoin", RMRoadJoinHologram)
finish(holo_join)

holo_adjust = make_bp("Holograms", "Holo_RoadAdjust", RMRoadAdjustHologram)
finish(holo_adjust)
holo_smooth = make_bp("Holograms", "Holo_RoadSmooth", RMRoadSmoothHologram)
finish(holo_smooth)
# Side Slopes build modes (1.8.0): the bank's kind, with its angle in the name.
bm_slope_normal = make_bp("Holograms", "BM_SlopeNormal", BuildModeDescriptor)
setp(cdo(bm_slope_normal), text("Normal slope (34°)", "BuildMode.SlopeNormal"), "m_display_name", "mDisplayName")
setp(cdo(bm_slope_normal), text("Banks at 1 : 1.5 (about 34 degrees), down to ground up to 8 m below the edge. Easy to walk and drive on.", "BuildMode.SlopeNormal.Desc"), "m_description", "mDescription")
finish(bm_slope_normal)
bm_slope_steep = make_bp("Holograms", "BM_SlopeSteep", BuildModeDescriptor)
setp(cdo(bm_slope_steep), text("Steep slope (53°)", "BuildMode.SlopeSteep"), "m_display_name", "mDisplayName")
setp(cdo(bm_slope_steep), text("Banks at 1 : 0.75 (about 53 degrees), down to ground up to 16 m below the edge: as far out as a normal bank 8 m deep. Too steep to walk up.", "BuildMode.SlopeSteep.Desc"), "m_description", "mDescription")
finish(bm_slope_steep)
bm_slope_straight = make_bp("Holograms", "BM_SlopeStraight", BuildModeDescriptor)
setp(cdo(bm_slope_straight), text("Straight wall (90°)", "BuildMode.SlopeStraight"), "m_display_name", "mDisplayName")
setp(cdo(bm_slope_straight), text("A straight wall from the edge down to the ground, however far below (up to 100 m); not possible where there is no ground below.", "BuildMode.SlopeStraight.Desc"), "m_description", "mDescription")
finish(bm_slope_straight)
bm_slope_arch = make_bp("Holograms", "BM_SlopeArch", BuildModeDescriptor)
setp(cdo(bm_slope_arch), text("Single arch bridge", "BuildMode.SlopeArch"), "m_display_name", "mDisplayName")
setp(cdo(bm_slope_arch), text("Turns the whole road into a bridge with one flat arch from end to end (rise a fifth of its length): walls on both sides down to the arch, the arch's underside between them. Always built, wherever the ground is. Roads only.", "BuildMode.SlopeArch.Desc"), "m_description", "mDescription")
finish(bm_slope_arch)
bm_slope_bridge = make_bp("Holograms", "BM_SlopeBridge", BuildModeDescriptor)
setp(cdo(bm_slope_bridge), text("Arch bridge on pillars", "BuildMode.SlopeBridge"), "m_display_name", "mDisplayName")
setp(cdo(bm_slope_bridge), text("Turns the whole road into a bridge of flat arches on pillars between the ends: the higher the road, the longer the spans (about twice its height, 40 to 120 m) and the thicker the pillars. Each pillar goes straight down to the terrain (rocks ignored, up to 100 m); one that can't reach it is left out and the arch spans on to the next. With no pillar reaching the terrain it is a single arch. Where two bridge pieces meet (a cut road), each gets half a pillar. Roads only.", "BuildMode.SlopeBridge.Desc"), "m_description", "mDescription")
finish(bm_slope_bridge)
holo_slopes = make_bp("Holograms", "Holo_RoadSlopes", RMRoadSlopeHologram)
setp(cdo(holo_slopes), bm_slope_normal.generated_class(), "m_build_mode_slope_normal", "mBuildModeSlopeNormal")
setp(cdo(holo_slopes), bm_slope_steep.generated_class(), "m_build_mode_slope_steep", "mBuildModeSlopeSteep")
setp(cdo(holo_slopes), bm_slope_straight.generated_class(), "m_build_mode_slope_straight", "mBuildModeSlopeStraight")
setp(cdo(holo_slopes), bm_slope_arch.generated_class(), "m_build_mode_slope_arch", "mBuildModeSlopeArch")
setp(cdo(holo_slopes), bm_slope_bridge.generated_class(), "m_build_mode_slope_bridge", "mBuildModeSlopeBridge")
finish(holo_slopes)
# Stairs build modes (1.9.0).
bm_stairs_connect = make_bp("Holograms", "BM_StairsConnect", BuildModeDescriptor)
setp(cdo(bm_stairs_connect), text("Connect two ends", "BuildMode.StairsConnect"), "m_display_name", "mDisplayName")
setp(cdo(bm_stairs_connect), text("Click a free road end, then the end of another road as wide as the first: stairs join the two, up to 45 degrees.", "BuildMode.StairsConnect.Desc"), "m_description", "mDescription")
finish(bm_stairs_connect)
bm_stairs_convert = make_bp("Holograms", "BM_StairsConvert", BuildModeDescriptor)
setp(cdo(bm_stairs_convert), text("Convert", "BuildMode.StairsConvert"), "m_display_name", "mDisplayName")
setp(cdo(bm_stairs_convert), text("Aim at a sloped road, walking path or gap fill and click: it becomes stairs of the same shape. On stairs: turns them back.", "BuildMode.StairsConvert.Desc"), "m_description", "mDescription")
finish(bm_stairs_convert)
bm_stairs_curves = make_bp("Holograms", "BM_StairsCurves", BuildModeDescriptor)
setp(cdo(bm_stairs_curves), text("Between two curves", "BuildMode.StairsCurves"), "m_display_name", "mDisplayName")
setp(cdo(bm_stairs_curves), text("Click two edges at different heights (road and walking path sides, road ends, intersection curbs): the steps change from the first curve into the second. Hold the snap key to use only the part of the longer curve opposite the shorter one.", "BuildMode.StairsCurves.Desc"), "m_description", "mDescription")
finish(bm_stairs_curves)
holo_stairs = make_bp("Holograms", "Holo_RoadStairs", RMRoadStairsHologram)
setp(cdo(holo_stairs), bm_stairs_connect.generated_class(), "m_build_mode_stairs_connect", "mBuildModeStairsConnect")
setp(cdo(holo_stairs), bm_stairs_convert.generated_class(), "m_build_mode_stairs_convert", "mBuildModeStairsConvert")
setp(cdo(holo_stairs), bm_stairs_curves.generated_class(), "m_build_mode_stairs_curves", "mBuildModeStairsCurves")
finish(holo_stairs)

holo_gantry = make_bp("Holograms", "Holo_SignGantry", RMGantryHologram)
finish(holo_gantry)
# Curved beam build mode (1.8.0): Follow the Curve (the default build mode is the two clicks).
bm_beam_follow = make_bp("Holograms", "BM_BeamFollow", BuildModeDescriptor)
setp(cdo(bm_beam_follow), text("Follow the Curve", "BuildMode.BeamFollow"), "m_display_name", "mDisplayName")
setp(cdo(bm_beam_follow), text("Aim at a road (its top every 1 m across, out to its edges, or under its arch), a fence wall (every 1 m in height), an intersection curb or a tunnel (along it, every eighth of its arch; or the arch at its end): the beam follows it. One click builds it; scroll rolls it about its centre line; H and the nudge keys move it sideways and up or down.", "BuildMode.BeamFollow.Desc"), "m_description", "mDescription")
finish(bm_beam_follow)
holo_curved_beam = make_bp("Holograms", "Holo_CurvedBeam", RMCurvedBeamHologram)
setp(cdo(holo_curved_beam), bm_beam_follow.generated_class(), "m_build_mode_follow", "mBuildModeFollow")
finish(holo_curved_beam)
holo_barrier = make_bp("Holograms", "Holo_BoomBarrier", RMBarrierHologram)
finish(holo_barrier)
holo_tunnel = make_bp("Holograms", "Holo_Tunnel", RMTunnelHologram)
finish(holo_tunnel)

holo_marking = make_bp("Holograms", "Holo_Marking", RMMarkingHologram)
finish(holo_marking)

holo_fence_cut = make_bp("Holograms", "Holo_FenceCut", RMRoadCutHologram)
setp(cdo(holo_fence_cut), True, "m_fence_tool", "mFenceTool")
finish(holo_fence_cut)

holo_fence_join = make_bp("Holograms", "Holo_FenceJoin", RMFenceJoinHologram)
finish(holo_fence_join)

# Lane Paint moved to the customizer (Road Lines tab): remove its build-menu assets.
for old in ("Unlocks/Recipe_LanePaint", "Buildables/Desc_LanePaint", "Buildables/Build_LanePaint",
            "Holograms/Holo_LanePaint", "Holograms/BM_LaneMenu",
            "Holograms/BM_PickEnds",
            # Medium lane markings dropped (markings scale with the lane), and the build menu section they had.
            "Customization/RoadLines_MarkArrowMedium", "Customization/Recipe_RoadLines_MarkArrowMedium",
            "Customization/RoadLines_MarkNumberMedium", "Customization/Recipe_RoadLines_MarkNumberMedium",
            "Unlocks/Recipe_LaneArrowMedium", "Buildables/Desc_LaneArrowMedium", "Buildables/Build_LaneArrowMedium",
            "Unlocks/Recipe_LaneNumberMedium", "Buildables/Desc_LaneNumberMedium", "Buildables/Build_LaneNumberMedium",
            "Buildables/SC_LaneMarkings",
            "Holograms/BM_BeamTwoClicks"):  # 1.8.0 dev: duplicated the curved beam's Default build mode
    path = ROOT + "/" + old
    try:
        if unreal.load_asset(path + "." + old.split("/")[-1]):
            eal.delete_asset(path)
            log("Deleted " + path)
    except Exception as e:
        log("  ! could not delete %s: %s" % (path, e))


log("== Sub-category ==")
subcat = None
if VehiclePathSubCat:
    subcat_bp = make_bp("Buildables", "SC_Roads", VehiclePathSubCat)
    setp(cdo(subcat_bp), text("Roads", "Menu.Roads"), "m_display_name", "mDisplayName")
    setp(cdo(subcat_bp), 0.5, "m_menu_priority", "mMenuPriority")
    finish(subcat_bp)
    subcat = subcat_bp.generated_class()

# Fence walls: own section "Fence Walls" in the Road Maker tab; unlocked by the game's Tier 1
# Base Building milestone (added at runtime by the world module), not by the Road Maker milestone.
FENCE_WALLS = {"FenceWall_Concrete", "FenceWall_Ficsit", "FenceWall_Steel", "FenceWall_ConcreteLow", "FenceWall_FicsitLow", "FenceWall_SteelLow"}
# The looks the customizer's Material tab switches between (concrete, FICSIT, steel), per wall height.
TALL_LOOKS = ("FenceWall_Concrete", "FenceWall_Ficsit", "FenceWall_Steel")
LOW_LOOKS = ("FenceWall_ConcreteLow", "FenceWall_FicsitLow", "FenceWall_SteelLow")
# Everything in the Fence Walls section (the steel mesh wall too).
WALLS_MENU = FENCE_WALLS | {"Fence_GridTall", "FenceWall_Sign", "FenceWall_SignLow"}
# Curved beams: own section "Curved Beams" in the Road Maker tab, unlocked with the Road Maker milestone.
BEAMS_MENU = {"CurvedBeam_Painted", "CurvedBeam_Steel", "CurvedBeam_Cross", "CurvedBeam_Metal",
              "CurvedBeam_Concrete", "CurvedBeam_Cable", "CurvedBeam_CableCluster", "CurvedBeam_Shelf"}

basic_steel = None
for sname in ("Schematic_3-1", "Schematic_3-2", "Schematic_3-3", "Schematic_3-4"):
    scls = load_game_class(sname)
    if not scls:
        continue
    dn = str(getp(unreal.get_default_object(scls), "m_display_name", "mDisplayName") or "")
    log("  %s = '%s'" % (sname, dn))
    if "steel" in dn.lower():
        basic_steel = scls
if not basic_steel:
    log("  ! 'Basic Steel Production' not found by name")
recipe_unlocked_by = {}
# Texture layout of each game wall material on the fence wall (see FRMWallTexLayout):
# (u at panel centre, u per metre, v at the top, v per metre, mirrored half panel)
WALL_LAYOUTS = {
    "FenceWall_Concrete": (0.0, 0.214, 0.021, 0.21675, True),
    "FenceWall_Ficsit": (0.0, 0.214, 0.021, 0.21675, True),
    "FenceWall_Steel": (0.0, 0.214, 0.021, 0.21675, True),
    # 1 m walls: their layouts are set in code (ARMBuildableFence::GetWallLayout).
    "FenceWall_ConcreteLow": (0.0, 0.214, 0.535, 0.21675, True),
    "FenceWall_FicsitLow": (0.0, 0.25, 0.0, 1.0, False),
    "FenceWall_SteelLow": (0.0, 0.25, 0.0, 1.0, False),
}
fence_wall_classes = {}
wall_subcat = None
if WallsSubCat:
    wsc = make_bp("Buildables", "SC_FenceWalls", WallsSubCat)
    setp(cdo(wsc), text("Fence Walls", "Menu.FenceWalls"), "m_display_name", "mDisplayName")
    setp(cdo(wsc), 0.7, "m_menu_priority", "mMenuPriority")
    finish(wsc)
    wall_subcat = wsc.generated_class()
else:
    log("  ! SC_Walls not found: fence walls go in the Roads section")

# Road Maker: own build menu tab (same look as the game's tabs: a child of the Vehicles category) with the
# pieces (section "Roads") and the tools ("Edit road", "Edit fence") together (issue #34). The asset and the text
# key keep their old "RoadTools" names.
road_tools_cat = None
edit_road_subcat = None
edit_fence_subcat = None
lane_marking_subcat = None
beam_subcat = None
if VehicleCat:
    rtc = make_bp("Buildables", "BC_RoadTools", VehicleCat)
    rc_cdo = cdo(rtc)
    setp(rc_cdo, text("Road Maker", "Menu.RoadTools"), "m_display_name", "mDisplayName")
    base_prio = getp(unreal.get_default_object(VehicleCat), "m_menu_priority", "mMenuPriority") or 0.0
    setp(rc_cdo, float(base_prio) + 0.5, "m_menu_priority", "mMenuPriority")
    finish(rtc)
    road_tools_cat = rtc.generated_class()
if VehiclePathSubCat:
    erc = make_bp("Buildables", "SC_EditRoad", VehiclePathSubCat)
    setp(cdo(erc), text("Edit road", "Menu.EditRoad"), "m_display_name", "mDisplayName")
    setp(cdo(erc), 1.0, "m_menu_priority", "mMenuPriority")
    finish(erc)
    edit_road_subcat = erc.generated_class()
    efc = make_bp("Buildables", "SC_EditFence", VehiclePathSubCat)
    setp(cdo(efc), text("Edit fence", "Menu.EditFence"), "m_display_name", "mDisplayName")
    setp(cdo(efc), 2.0, "m_menu_priority", "mMenuPriority")
    finish(efc)
    edit_fence_subcat = efc.generated_class()
    cbc = make_bp("Buildables", "SC_CurvedBeams", VehiclePathSubCat)
    setp(cdo(cbc), text("Curved Beams", "Menu.CurvedBeams"), "m_display_name", "mDisplayName")
    setp(cdo(cbc), 0.8, "m_menu_priority", "mMenuPriority")
    finish(cbc)
    beam_subcat = cbc.generated_class()
    lane_marking_subcat = None
# Road Tools entries and their section.
MARKING_TOOLS = ("LaneArrow", "LaneNumber", "LaneVehicle", "LaneText")  # painted from the customizer (Road Lines), not in the build menu
ROAD_TOOLS_MENU = {"RoadCut": "road", "RoadJoin": "road", "RoadSplit": "road", "RoadMerge": "road", "RoadAdjust": "road", "RoadSmooth": "road", "RoadSlopes": "road", "RoadStairs": "road", "FenceCut": "fence", "FenceJoin": "fence"}

base_building = None
for sname in ("Schematic_1-1", "Schematic_1-2", "Schematic_1-3"):
    scls = load_game_class(sname)
    if not scls:
        continue
    dn = str(getp(unreal.get_default_object(scls), "m_display_name", "mDisplayName") or "")
    log("  %s = '%s'" % (sname, dn))
    if "base building" in dn.lower():
        base_building = scls
if not base_building:
    base_building = load_game_class("Schematic_1-1")
    log("  ! 'Base Building' not found by name, using Schematic_1-1")
wall_recipes = []
fence_wall_recipes = {}

# name, parent, hologram, display, description, props, recipe ingredients, icons, materials
TOOLS = [
    ("Road_1x", RMBuildableRoad, holo_road, "Road (1 wide)", "A road one foundation wide, with asphalt on top and concrete sides. Click the start, click the end: it curves like a vehicle path, snaps to road ends and foundation edges, and the mouse wheel turns it. Hold the snap key and aim at a built road (or an intersection curb) to build a road right beside it, edge to edge and flush, in one click. Press Alt to turn the road limits off or on (off: up to 1 km long, any turn or slope, the build gun reaches 1 km; remembered). Lines are set in the customizer (Road Lines). Free to build.",
     {"m_width_in_foundations": 1}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("Road_2x", RMBuildableRoad, holo_road, "Road (2 wide)", "A road two foundations wide, with asphalt on top and concrete sides. Click the start, click the end: it curves like a vehicle path, snaps to road ends and foundation edges, and the mouse wheel turns it. Hold the snap key and aim at a built road (or an intersection curb) to build a road right beside it, edge to edge and flush, in one click. Press Alt to turn the road limits off or on (off: up to 1 km long, any turn or slope, the build gun reaches 1 km; remembered). Lines are set in the customizer (Road Lines). Free to build.",
     {"m_width_in_foundations": 2}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("Road_3x", RMBuildableRoad, holo_road, "Road (3 wide)", "A road three foundations wide, with asphalt on top and concrete sides. Click the start, click the end: it curves like a vehicle path, snaps to road ends and foundation edges, and the mouse wheel turns it. Hold the snap key and aim at a built road (or an intersection curb) to build a road right beside it, edge to edge and flush, in one click. Press Alt to turn the road limits off or on (off: up to 1 km long, any turn or slope, the build gun reaches 1 km; remembered). Lines are set in the customizer (Road Lines). Free to build.",
     {"m_width_in_foundations": 3}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("Road_4x", RMBuildableRoad, holo_road, "Road (4 wide)", "A road four foundations wide, with asphalt on top and concrete sides. Click the start, click the end: it curves like a vehicle path, snaps to road ends and foundation edges, and the mouse wheel turns it. Hold the snap key and aim at a built road (or an intersection curb) to build a road right beside it, edge to edge and flush, in one click. Press Alt to turn the road limits off or on (off: up to 1 km long, any turn or slope, the build gun reaches 1 km; remembered). Lines are set in the customizer (Road Lines). Free to build.",
     {"m_width_in_foundations": 4}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("RoadCut", RMBuildableRoadTool, holo_cut, "Cut Road", "Aim at a road: the orange outline shows where it is cut. Click to split it there into two roads that keep its curve, lines and paint; train tracks and vehicle paths on it are cut too. Build mode \"Cut also fences\" also cuts the road's own fences at the same place (white outlines). Free.",
     {}, [], road_icons, {}),
    ("RoadSplit", RMBuildableRoadTool, holo_split, "Split Road", "Aim across a road 2 or more wide: the cyan line shows where it is split lengthwise, in steps of 8 m. Click to replace it with two roads side by side that keep its curve, lines and paint (a 2 wide road becomes two 1 wide roads, a 4 wide one for example 1 + 3). Free.",
     {}, [], road_icons, {}),
    ("RoadJoin", RMBuildableRoadTool, holo_join, "Join Road", "The opposite of Cut Road. Aim near where two roads meet end to end: the green outline shows the joined road; click to replace the two with one road along both, with the aimed road's lanes, material and paint. They must be the same width, continue smoothly into each other and follow the one curve a single road would have (two pieces of a cut road always do; a straight piece and a curved one cannot be joined), and the joined road must not be too long. Markings, paths, tracks and fences stay where they are. Free.",
     {}, [], road_icons, {}),
    ("RoadMerge", RMBuildableRoadTool, holo_merge, "Merge Road", "The opposite of Split Road. Click a road to pick it (white outline), then click the road right beside it: edge to edge, at the same height, starting and ending together. The green outline shows the merged road; click to replace the two with one road of their combined width (at most 4 wide), with the first road's lanes, material and paint (side lines on if either had them). Markings, paths, tracks and fences stay where they are. Click the picked road again to drop it. Free.",
     {}, [], road_icons, {}),
    ("RoadAdjust", RMBuildableRoadTool, holo_adjust, "Adjust Joint", "Orange circles mark the road ends near you. Click one to grab that end (and the end of the road joined to it, when two roads meet end to end), then move it like a road end: the snap key snaps it to a free road end, hold H to nudge it. A straight road stays straight, turning round its other end; a curved road follows as a curve and meets a straight one flush (between two curved roads the mouse wheel turns the joint). The roads follow as holograms; click again to replace them, keeping their other ends, lines and paint. Ends joined to an intersection stay. Free.",
     {}, [], road_icons, {}),
    ("RoadSmooth", RMBuildableRoadTool, holo_smooth, "Smooth Joint", "Rounds the corner where two roads meet. Orange circles mark the joints of two road ends near you. Click one, then aim away from it: both roads are cut back by the same distance (shown on screen, in metres) and a new curve joins them, meeting both flush. The roads and the curve show as holograms; click again to build it. The curve takes the first road's width, lines, material and paint. Works on bends that are already smooth too, to widen them. Where three or more roads meet at one point, it makes an intersection instead: every road is cut back by the distance you set and joined by curved curbs. Not at existing intersections. Free.",
     {}, [], road_icons, {}),
    ("RoadSlopes", RMBuildableRoadTool, holo_slopes, "Side Slopes", "Banks a raised road, walking path or intersection down to the terrain (cement blocks, solid). Build modes: Normal slope (1 : 1.5, 34 degrees, down to 8 m), Steep slope (1 : 0.75, 53 degrees, down to 16 m) Straight wall (straight down to the ground, up to 100 m) , Single arch bridge (roads only, both sides: one flat arch end to end) and Arch bridge on pillars (flat arches between pillars down to the terrain). Roads: aim at the side you want, the cyan cage shows its bank; click to add it (each side on its own, other roads are ignored). Intersections: curb by curb. Hold the snap key for both sides / all curbs. None where the ground is level with the edge; not possible where the ground is further below than the mode allows (red lines). Aim at a bank of the build mode's kind (red cage) and click to remove it; a bank of another kind is changed to it. Off on new pieces; cut, adjusted and copied roads keep them and are measured again. Free.",
     {}, [], road_icons, {}),
    ("RoadStairs", RMBuildableRoadTool, holo_stairs, "Stairs", "Concrete stairs with steps of about 50 cm like the stair foundations. Build modes. Connect two ends: click a free road end, then the end of another road as wide as the first; stairs join the two along the curve a road would take (up to 45 degrees). Between two curves: click two edges at different heights (road and walking path sides, road ends, intersection curbs); the steps change from the first curve into the second. Convert: aim at a sloped road, walking path or gap fill, the cyan lines show its steps; click to turn it into stairs, click stairs (red lines) to turn them back. Click something picked again to drop it. The road tools, fences and side slopes work on stairs made from roads. Free.",
     {}, [], road_icons, {}),
    ("FenceCut", RMBuildableRoadTool, holo_fence_cut, "Cut Fence", "Aim at a road fence or fence wall: the orange outline shows where it is cut. Click to split it there into two that keep its course, side, material and paint. Hold the snap key near a road end (for example where the road was cut) to snap the cut in line with it. Nothing else is cut. Free.",
     {}, [], fence_icons, {}),
    ("FenceJoin", RMBuildableRoadTool, holo_fence_join, "Join Fence", "The opposite of Cut Fence. Aim near where two road fences or fence walls meet end to end: the green outline shows the joined fence; click to replace the two with one fence along both, with the aimed fence's side, material and paint. They must be the same kind (and look), have the road on the same side, continue smoothly into each other and follow the one curve a single fence would have (two pieces of a cut fence always do; a straight piece and a curved one cannot be joined). Any length up to 1 km. Free.",
     {}, [], fence_icons, {}),
    ("Fence_GuardRail", RMBuildableFence, holo_fence, "Guard Rail", "Metal guard rail. Aim at a road to follow its edge. Hold the snap key and aim at another road fence to replace it. Cost is per 4 m.",
     {"m_fence_type": "GUARD_RAIL"}, [(Desc_IronPlate, 1), (Desc_IronRod, 1)], fence_icons, {"m_main_material": mat_metal}),
    ("Fence_Jersey", RMBuildableFence, holo_fence, "Cement Blocks", "Concrete road barrier. Aim at a road to follow its edge. Hold the snap key and aim at another road fence to replace it. Cost is per 4 m.",
     {"m_fence_type": "JERSEY_BARRIER"}, [(Desc_Cement, 3)], fence_icons, {"m_main_material": mat_concrete}),
    ("Fence_Grid", RMBuildableFence, holo_fence, "Metal Grid Fence", "Metal grid fence. Aim at a road to follow its edge. Hold the snap key and aim at another road fence to replace it. Cost is per 4 m.",
     {"m_fence_type": "GRID_FENCE"}, [(Desc_IronRod, 1), (Desc_Wire, 2)], fence_icons, {"m_main_material": mat_metal, "m_panel_material": mat_grid}),
    ("Fence_GridTall", RMBuildableFence, holo_fence, "Steel Mesh Fence Wall", "4 m steel frame with a diamond wire mesh. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it, or hold the snap key to replace it. Cost is per 4 m.",
     {"m_fence_type": "GRID_FENCE_TALL", "m_edge_inset": 0.0}, [(Desc_SteelBeam, 1)], fence_icons, {"m_main_material": mat_metal, "m_panel_material": mat_grid}),
    ("FenceWall_Concrete", RMBuildableFence, holo_fence, "Concrete Fence Wall", "4 m concrete wall, 0.5 m thick. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it. Can be painted. Cost is per 4 m.",
     {"m_fence_type": "CONCRETE_WALL", "m_edge_inset": 0.0}, COST_CONCRETE_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("FenceWall_ConcreteLow", RMBuildableFence, holo_fence, "Concrete Fence Wall 1 m", "1 m concrete wall, 0.5 m thick, plain concrete without the panel grooves: kerbs, parking edges, planters. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it (1 m and 4 m walls stack together). Can be painted; the customizer's Material tab switches between concrete, FICSIT and steel. Costs what the 4 m wall does. Cost is per 4 m.",
     {"m_fence_type": "CONCRETE_WALL", "m_edge_inset": 0.0, "m_wall_height": 100.0}, COST_CONCRETE_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("FenceWall_Ficsit", RMBuildableFence, holo_fence, "FICSIT Fence Wall", "4 m FICSIT wall, 0.5 m thick. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it. Can be painted; the customizer's Material tab switches between concrete, FICSIT and steel. Cost is per 4 m.",
     {"m_fence_type": "FICSIT_WALL", "m_edge_inset": 0.0}, COST_FICSIT_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("FenceWall_FicsitLow", RMBuildableFence, holo_fence, "FICSIT Fence Wall 1 m", "1 m FICSIT wall, 0.5 m thick, like the game's 1 m FICSIT wall. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it (1 m and 4 m walls stack together). Can be painted; the customizer's Material tab switches between concrete, FICSIT and steel. Costs what the 4 m wall does. Cost is per 4 m.",
     {"m_fence_type": "FICSIT_WALL", "m_edge_inset": 0.0, "m_wall_height": 100.0}, COST_FICSIT_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("FenceWall_Sign", RMBuildableSignWall, holo_fence, "Sign Wall", "4 m wall, 0.5 m thick, that shows a sign design along its whole road side, repeated every 8 m (the design of an 8 x 4 m billboard). Press E on it to edit the design with the game's sign editor. Aim at a road to follow its edge, or at an intersection to follow its curb; scroll with the snap key held to turn it round; aim at the upper or lower half of a fence wall to stack another above or below it. Ends and top in matte metal, circuit grooves on the back. Cost is per 8 m, like a Small Billboard.",
     {"m_fence_type": "SIGN_WALL", "m_edge_inset": 0.0}, [(Desc_EncasedBeam, 3), (Desc_CopperSheet, 4), (Desc_CrystalOscillator, 1)], fence_icons, {}),
    ("FenceWall_SignLow", RMBuildableSignWall, holo_fence, "Sign Wall 1 m", "1 m wall, 0.5 m thick, that shows a sign design along its whole road side, repeated every 8 m (the design of a 4 m Label Sign, scaled up to 8 x 1 m). Press E on it to edit the design with the game's sign editor. Aim at a road to follow its edge, or at an intersection to follow its curb; scroll with the snap key held to turn it round; aim at the upper or lower half of a fence wall to stack another above or below it (1 m and 4 m walls stack together). Ends and top in matte metal, circuit grooves on the back. Costs what the 4 m sign wall does. Cost is per 8 m.",
     {"m_fence_type": "SIGN_WALL", "m_edge_inset": 0.0, "m_wall_height": 100.0, "m_sign_class": native_class("RMSignWallSignLabel")}, [(Desc_EncasedBeam, 3), (Desc_CopperSheet, 4), (Desc_CrystalOscillator, 1)], fence_icons, {}),
    ("FenceWall_Steel", RMBuildableFence, holo_fence, "Steel Fence Wall", "4 m steel wall, 0.5 m thick. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it. Can be painted; the customizer's Material tab switches between concrete, FICSIT and steel. Cost is per 4 m.",
     {"m_fence_type": "STEEL_WALL", "m_edge_inset": 0.0}, COST_STEEL_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("FenceWall_SteelLow", RMBuildableFence, holo_fence, "Steel Fence Wall 1 m", "1 m steel wall, 0.5 m thick, a solid wall with the look of the game's 1 m steel wall. Aim at a road to follow its edge (centred on the edge), or at an intersection to follow its curb; aim at the upper or lower half of a fence wall to stack another above or below it (1 m and 4 m walls stack together). Can be painted; the customizer's Material tab switches between concrete, FICSIT and steel. Costs what the 4 m wall does. Cost is per 4 m.",
     {"m_fence_type": "STEEL_WALL", "m_edge_inset": 0.0, "m_wall_height": 100.0}, COST_STEEL_WALL, fence_icons, {"m_main_material": mat_concrete}),
    ("SignGantry", RMBuildableGantry, holo_gantry, "Sign Gantry", "Two steel columns on the fence lines of a road and a beam across it, at least 8 m above the road. Click the first side (a road or walking path edge), then the other side: the same road's other edge, or the far edge of a road or walking path beside it, so one gantry spans the whole carriageway. Then the mouse sets the height of the beam (every 2 m) and a click builds it. Aim a sign at the beam or a column to put it flat on that face, every 2 m (scroll turns it 45 degrees). Cost is per 8 m of steel.",
     {}, [(Desc_SteelBeam, 1), (Desc_SteelPipe, 1)], road_icons, {"m_main_material": mat_metal}),
    ("CurvedBeam_Painted", RMBuildableCurvedBeam, holo_curved_beam, "Curved Painted Beam", "The game's Painted Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, COST_PAINTED_BEAM, beam_icons, {}),
    ("CurvedBeam_Steel", RMBuildableCurvedBeam, holo_curved_beam, "Curved H-Beam", "The game's H-Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, COST_H_BEAM, h_beam_icons, {}),
    ("CurvedBeam_Cross", RMBuildableCurvedBeam, holo_curved_beam, "Curved Cross Beam", "The game's Cross Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, COST_CROSS_BEAM, cross_beam_icons, {}),
    ("CurvedBeam_Metal", RMBuildableCurvedBeam, holo_curved_beam, "Curved Metal Beam", "The game's Metal Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, COST_METAL_BEAM, metal_beam_icons, {}),
    ("CurvedBeam_Concrete", RMBuildableCurvedBeam, holo_curved_beam, "Curved Round Concrete Beam", "The game's Round Concrete Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, more_beam_info["CurvedBeam_Concrete"][2], more_beam_info["CurvedBeam_Concrete"][3], {}),
    ("CurvedBeam_Cable", RMBuildableCurvedBeam, holo_curved_beam, "Curved Braided Cable", "The game's Braided Cable, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, more_beam_info["CurvedBeam_Cable"][2], more_beam_info["CurvedBeam_Cable"][3], {}),
    ("CurvedBeam_CableCluster", RMBuildableCurvedBeam, holo_curved_beam, "Curved Braided Cable Cluster", "The game's Braided Cable Cluster, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, more_beam_info["CurvedBeam_CableCluster"][2], more_beam_info["CurvedBeam_CableCluster"][3], {}),
    ("CurvedBeam_Shelf", RMBuildableCurvedBeam, holo_curved_beam, "Curved Shelf Beam", "The game's Shelf Beam, bent into a smooth curve. Click a surface for the base: the beam leaves it straight out (scroll turns the base). Then click a surface for the end: the beam arrives straight into it (scroll turns the end). If the ends are turned differently the beam twists evenly between them, the shortest way round. The ends snap to the ends of beams, a 1 m grid on foundations, walls and beams, road ends (every 1 m), fence walls and tunnels. Up to 1 km long. Follow the Curve build mode: the beam follows a road, a fence wall, an intersection curb or a tunnel. Wall attachments and signs snap to its sides every 1 m. Can be painted. Cost is per 4 m, like the game's beams.",
     {}, more_beam_info["CurvedBeam_Shelf"][2], more_beam_info["CurvedBeam_Shelf"][3], {}),
    ("BoomBarrier", RMBuildableBarrier, holo_barrier, "Boom Barrier", "A post on a road's fence line with a red and white hologram arm across the road. Click the side for the post (a road or walking path edge), then the other side straight across: the arm reaches it (2 to 20 m). On foundations the post and the arm's end snap to the foundation grid; scroll turns the arm by 90 degrees. Press E on it to choose its mode, shown by the post's light: Automatic (orange: the arm draws back while a vehicle is near), Always open (green), Always closed (red: self-driving vehicles coming towards it stop, and drive on when it opens; vehicles driven by a player are never stopped). The arm is a hologram: players, creatures and vehicles go through it, and the vehicle paths stay as they are. The body can be painted: the post takes the primary colour, its lenses glow in the secondary colour. With Automated Machines, its window has an Automation button: set the mode from events, and know when a vehicle is waiting.",
     {}, [(Desc_SteelPipe, 2), (Desc_CopperSheet, 2)], road_icons, {"m_post_material": mat_metal}),
    ("Tunnel", RMBuildableTunnel, holo_tunnel, "Tunnel Arch", "A rounded concrete arch over roads, a tunnel shell following their curve. Click the first side: a road or walking path edge, or a fence wall (the arch then rises from its top). Click the other side: the same road's other edge, the far edge of a road beside it, or another fence wall; the arch spans everything between and runs along the whole stretch where the two sides run side by side (cut the road or fence for a shorter tunnel). Then aim up or down to set the arc, up to a semicircle (the angle is shown on screen), and click to build. Ceiling lights hang inside it; wall attachments snap to nine points around the arch, inside and outside. Paintable. Cost is per 16 m2 of shell.",
     {}, COST_CONCRETE_WALL, road_icons, {}),
    ("LaneArrow", RMBuildableMarking, holo_marking, "Lane Arrow", "Paints an arrow on a lane of a road. Aim at a road: it snaps to the middle of the lane you aim at and points the way you are looking along the road. The mouse wheel picks the arrow (straight, left, right, straight or left, straight or right, left or right). It takes the colour of the road's lane lines (the cyberpunk road's glow too); repaint it with the paint gun, or change its look in the customizer's Material tab. Dismantle it on its own or with the road. Free to build.",
     {"m_kind": "ARROW"}, [], road_icons, {}),
    ("LaneNumber", RMBuildableMarking, holo_marking, "Lane Number", "Paints a single digit (0 to 9) on a lane of a road, for speed limits and lane numbers. Aim at a road: it snaps to the middle of the lane you aim at and reads upright for traffic driving the way you are looking along the road. The mouse wheel picks the digit. It takes the colour of the road's lane lines (the cyberpunk road's glow too); repaint it with the paint gun, or change its look in the customizer's Material tab. Dismantle it on its own or with the road. Free to build.",
     {"m_kind": "DIGIT"}, [], road_icons, {}),
    ("LaneVehicle", RMBuildableMarking, holo_marking, "Lane Vehicle", "Paints a vehicle's map icon (Tractor, Truck, Explorer, Factory Cart or Cyberwagon) on a lane of a road, to mark lanes for one kind of vehicle. Aim at a road: it snaps to the middle of the lane you aim at and points the way you are looking along the road. The mouse wheel picks the vehicle. It takes the colour of the road's lane lines (the cyberpunk road's glow too); repaint it with the paint gun, or change its look in the customizer's Material tab. Dismantle it on its own or with the road. Free to build.",
     {"m_kind": "VEHICLE"}, [], road_icons, {}),
    ("LaneText", RMBuildableMarking, holo_marking, "Lane Text", "Text painted down a lane of a road, one upright character after another, read from top to bottom looking down the lane (the first character is the farthest). Any language. Chosen in the customizer (Road Lines > Markings): write the text in its box (R opens it again), aim at a lane and click. It takes the colour of the road's lane lines (the cyberpunk road's glow too). A paint job: to change it, dismantle it and paint it again; middle click copies its text. Free to build.",
     {"m_kind": "TEXT"}, [], road_icons, {}),
    ("WalkingPath_2m", RMBuildableRoad, holo_road, "Walking Path (2 m)", "A walking path two metres wide: concrete blocks on top, concrete sides, one dashed middle line. Hold the snap key and aim at a road (or an intersection curb) to build it right beside the road, edge to edge and flush, along its whole length: with one on each side, a 1-wide road becomes 1.5 foundations wide, and fences snap to the path's outer edge. Click the start, click the end to build one on its own; it snaps to walking path ends. No vehicle paths, tracks or lane markings on it. Nudge it up for a raised sidewalk. The look (Concrete Blocks, Asphalt, Cyberpunk) is set in the customizer's Material tab, the middle line in Road Lines. Free to build.",
     {"m_width_in_foundations": 1, "m_width_cm": 200.0, "m_is_walking_path": True, "m_default_look": 1}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("WalkingPath_4m", RMBuildableRoad, holo_road, "Walking Path (4 m)", "A walking path four metres wide: concrete blocks on top, concrete sides. Hold the snap key and aim at a road (or an intersection curb) to build it right beside the road, edge to edge and flush, along its whole length: one on a side of a 1-wide road makes it 1.5 foundations wide, and fences snap to the path's outer edge. Or click the start, click the end: it snaps to 4 m walking path ends and to road ends every 2 m across. No vehicle paths, tracks or lane markings on it. Nudge it up for a raised sidewalk. Split Road makes two 2 m paths of it. The look (Concrete Blocks, Asphalt, Cyberpunk) is set in the customizer's Material tab; Road Lines adds a middle line and side lines. Free to build.",
     {"m_width_in_foundations": 1, "m_width_cm": 400.0, "m_is_walking_path": True, "m_default_look": 1, "m_edge_line_inset": 30.0}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("RoadIntersection", RMBuildableIntersection, holo_x, "Road Intersection", "Click free road ends (or free intersection ends) to pick them, up to 6, then click away from them to build: they are joined with curved curbs. Click a picked end again to drop it. Side lines are set in the customizer (Road Lines > Sidelines). Free to build.",
     {}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
    ("RoadFill", RMBuildableFill, holo_fill, "Gap Fill", "Fills the gap between roads with road surface, at their height. Click road, walking path and intersection edges around the area, in any order: they are cut where they cross, or joined by straight lines, and a yellow line closes the shape where the edges do not meet. Click inside the shape to build it. Click a picked edge again to drop it. It takes the look of the first edge's road; the customizer's Material tab and paint change it. Free to build.",
     {}, [], road_icons, {"m_top_material": mat_asphalt, "m_body_material": mat_concrete}),
]

MENU_ORDER = {"RoadCut": 1, "RoadJoin": 2, "RoadSplit": 3, "RoadMerge": 4, "RoadAdjust": 5, "RoadSmooth": 6, "RoadSlopes": 7, "RoadStairs": 8, "FenceCut": 3, "FenceJoin": 4, "Road_1x": 1, "Road_2x": 2, "Road_3x": 3, "Road_4x": 4, "RoadIntersection": 5, "RoadFill": 5.2, "WalkingPath_2m": 5.5, "WalkingPath_4m": 5.6,
              "Fence_GuardRail": 6, "Fence_Jersey": 7, "Fence_Grid": 8, "SignGantry": 9, "Tunnel": 10, "BoomBarrier": 11, "CurvedBeam_Painted": 100, "CurvedBeam_Steel": 101, "CurvedBeam_Cross": 102, "CurvedBeam_Metal": 103, "CurvedBeam_Concrete": 104, "CurvedBeam_Cable": 105, "CurvedBeam_CableCluster": 106, "CurvedBeam_Shelf": 107,
              "LaneArrow": 1, "LaneNumber": 2, "LaneVehicle": 3, "LaneText": 4, "Fence_GridTall": 1, "FenceWall_Concrete": 2, "FenceWall_Ficsit": 3, "FenceWall_Steel": 4, "FenceWall_Sign": 5,
              "FenceWall_ConcreteLow": 6, "FenceWall_FicsitLow": 7, "FenceWall_SteelLow": 8, "FenceWall_SignLow": 9}

FenceEnum = getattr(unreal, "RMFenceType", None)
MarkingKindEnum = getattr(unreal, "RMMarkingKind", None)

# Light default swatch for roads (lines would otherwise start FICSIT orange / grey).
light_swatch = None
for n in ("SwatchDesc_Concrete", "SwatchDesc_White", "SwatchDesc_Unpainted"):
    light_swatch = load_game_class(n)
    if light_swatch:
        log("  default road swatch: " + n)
        break
# Import every PNG in Tools/Icons (build menu icons and Road Lines icons).
import os
ICON_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "Icons")
tasks = []
for f in sorted(os.listdir(ICON_DIR)) if os.path.isdir(ICON_DIR) else []:
    if f.lower().endswith(".png"):
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", os.path.join(ICON_DIR, f))
        t.set_editor_property("destination_path", ROOT + "/Icons")
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", True)
        tasks.append(t)
if tasks:
    asset_tools.import_asset_tasks(tasks)
    log("  imported %d icons" % len(tasks))
# The Lane Vehicle tile is drawn into a new icon in game (with the game's cart on top): keep it whole and sharp,
# always loaded at full size (no streaming, no mips, no compression).
try:
    tile = unreal.load_asset(ROOT + "/Icons/T_RoadLines_MarkVehicle")
    if tile:
        tile.set_editor_property("never_stream", True)
        tile.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        tile.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        tile.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
        eal.save_loaded_asset(tile, only_if_is_dirty=False)
        log("  Lane Vehicle tile: full size, never streamed")
except Exception as e:
    log("  ! Lane Vehicle tile settings: %s" % e)
# T_RM_FlatNormal: a flat normal map (straight out of the surface), for game materials whose own normal map is laid
# out for another mesh (the guard rail posts: their rounded edges come from the mesh's normals).
try:
    fn = unreal.load_asset(ROOT + "/Icons/T_RM_FlatNormal")
    if fn:
        fn.set_editor_property("srgb", False)
        fn.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        eal.save_loaded_asset(fn, only_if_is_dirty=False)
        log("  flat normal map")
except Exception as e:
    log("  ! flat normal map: %s" % e)
# T_RM_CyberCircuit: the cyberpunk road's circuit baked for Low quality (Tools/IconSource/bake_cyber_circuit.py):
# a height mask (linear, red channel), 48 x 16 m, tiling, with mips.
try:
    cc = unreal.load_asset(ROOT + "/Icons/T_RM_CyberCircuit")
    if cc:
        cc.set_editor_property("srgb", False)
        # Block compressed (DXT1, 4 bits per pixel: white lines on black keep crisp), ~1.3 MB with mips at 2048 x 1024.
        cc.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        cc.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        cc.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
        cc.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
        cc.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
        eal.save_loaded_asset(cc, only_if_is_dirty=False)
        log("  cyberpunk circuit texture (Low quality)")
except Exception as e:
    log("  ! cyberpunk circuit texture: %s" % e)
# Sign icons (T_RM_Sign_*): sharp UI textures, always loaded; they repeat left to right (the animated ones scroll).
for f in sorted(os.listdir(ICON_DIR)) if os.path.isdir(ICON_DIR) else []:
    if f.startswith("T_RM_Sign_") and f.lower().endswith(".png"):
        try:
            t = unreal.load_asset(ROOT + "/Icons/" + f[:-4])
            t.set_editor_property("never_stream", True)
            t.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
            t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
            t.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
            eal.save_loaded_asset(t, only_if_is_dirty=False)
            log("  sign icon texture " + f[:-4])
        except Exception as e:
            log("  ! sign icon %s: %s" % (f, e))

# Road Tools tab icon: the game's Vehicles tab brush (same size / look) with our glyph.
if road_tools_cat:
    try:
        glyph = unreal.load_asset(ROOT + "/Icons/T_Icon_RoadTools.T_Icon_RoadTools")
        brush = getp(unreal.get_default_object(VehicleCat), "m_category_icon", "mCategoryIcon")
        if glyph and brush is not None:
            brush.set_editor_property("resource_object", glyph)
            rtc_bp = unreal.load_asset(ROOT + "/Buildables/BC_RoadTools.BC_RoadTools")
            setp(cdo(rtc_bp), brush, "m_category_icon", "mCategoryIcon")
            finish(rtc_bp)
            log("  Road Tools tab icon set")
        else:
            log("  ! Road Tools tab icon: glyph or game brush missing")
    except Exception as e:
        log("  ! Road Tools tab icon: %s" % e)



def tool_icon(name):
    name = name.replace("Medium", "")  # medium markings use the small one's icon
    try:
        return unreal.load_asset("%s/Icons/T_Icon_%s.T_Icon_%s" % (ROOT, name, name))
    except Exception:
        return None



def bake_beam_mesh(c, mesh_path):
    """Copies a game beam mesh's first section into the curved beam's class (the game keeps no copy of a mesh's
    vertices at run time; the beam sweeps the mesh's cross-section along its curve). Only a real mesh: about 1 x 1 x 4 m."""
    try:
        mesh = unreal.load_asset(mesh_path)
    except Exception:
        mesh = None
    if not mesh:
        log("  ! curved beam: %s not found, the beam will be a plain box" % mesh_path)
        return
    try:
        box = mesh.get_bounding_box()
        size = box.max - box.min
        log("  curved beam mesh %s: size %.0f x %.0f x %.0f" % (mesh_path, size.x, size.y, size.z))
        res = unreal.KismetProceduralMeshLibrary.get_section_from_static_mesh(mesh, 0, 0)
        verts, tris, normals, uvs, tangents = res[0], res[1], res[2], res[3], res[4]
        log("  curved beam mesh: %d vertices, %d triangles" % (len(verts), len(tris) // 3))
        if len(verts) < 8 or max(size.x, size.y, size.z) < 300:
            log("  ! curved beam: the editor's copy of the mesh looks like a placeholder, not copied (plain box)")
            for prop in ("m_baked_vertices", "m_baked_triangles", "m_baked_normals", "m_baked_u_vs", "m_baked_tangents"):
                try:
                    c.set_editor_property(prop, [])
                except Exception:
                    pass
            return
        setp(c, list(verts), "m_baked_vertices")
        setp(c, [int(t) for t in tris], "m_baked_triangles")
        setp(c, list(normals), "m_baked_normals")
        setp(c, list(uvs), "m_baked_u_vs", "m_baked_uvs")
        setp(c, [t.tangent_x for t in tangents], "m_baked_tangents")
        for i in range(min(len(verts), 64)):
            v, n, uv = verts[i], normals[i], uvs[i]
            log("    v%d (%.1f, %.1f, %.1f) n (%.2f, %.2f, %.2f) uv (%.3f, %.3f)" % (i, v.x, v.y, v.z, n.x, n.y, n.z, uv.x, uv.y))
    except Exception as e:
        log("  ! curved beam mesh copy failed: %s" % e)


recipes = []
tool_recipe_classes = {}
tool_classes = {}

for (name, parent, holo, display, desc, props, cost, icons, mats) in TOOLS:
    log("== " + name + " ==")
    b = make_bp("Buildables", "Build_" + name, parent)
    c = cdo(b)
    setp(c, holo.generated_class(), "m_hologram_class", "mHologramClass")
    setp(c, text(display, name + ".Name"), "m_display_name", "mDisplayName")
    setp(c, text(desc, name + ".Desc"), "m_description", "mDescription")
    for k, v in props.items():
        if k == "m_fence_type" and FenceEnum is not None:
            v = getattr(FenceEnum, v, v)
        if k == "m_kind" and MarkingKindEnum is not None:
            v = getattr(MarkingKindEnum, v, v)
        setp(c, v, k)
    for k, m in mats.items():
        if m:
            setp(c, m, k)
    if parent in (RMBuildableRoad, RMBuildableIntersection, RMBuildableMarking, RMBuildableTunnel):
        setp(c, True, "allow_coloring", "m_allow_coloring", "mAllowColoring")
        setp(c, None, "m_default_swatch_customization_override", "mDefaultSwatchCustomizationOverride")
    if name in FENCE_WALLS:
        # Paintable like the game's concrete wall, with the same swatch group and default swatch.
        setp(c, True, "allow_coloring", "m_allow_coloring", "mAllowColoring")
        # Swatch group and default swatch of the matching game wall (FICSIT walls start in the
        # FICSIT factory colours, concrete walls in concrete).
        vanilla = {"FenceWall_Ficsit": VanillaFicsitWall, "FenceWall_FicsitLow": VanillaFicsitWall, "FenceWall_Steel": VanillaSteelWall,
                   "FenceWall_SteelLow": VanillaSteelWall}.get(name) or VanillaConcreteWall
        if vanilla:
            vw = unreal.get_default_object(vanilla)
            for prop in ("m_swatch_group", "m_default_swatch_customization_override"):
                v = getp(vw, prop)
                log("  %s: game wall %s %s = %s" % (name, vanilla.get_name(), prop, v))
                if v or prop == "m_default_swatch_customization_override":
                    setp(c, v, prop)
        elif light_swatch:
            setp(c, light_swatch, "m_default_swatch_customization_override")
        lay = WALL_LAYOUTS.get(name)
        if lay:
            for prop, val in zip(("m_wall_u_centre", "m_wall_u_per_metre", "m_wall_v_top", "m_wall_v_per_metre", "m_wall_mirror"), lay):
                setp(c, val, prop)
    if name == "BoomBarrier":
        # The body takes paint (primary: the shells, secondary: the lenses' glow), with the FICSIT wall's swatches: FICSIT by default.
        setp(c, True, "allow_coloring", "m_allow_coloring", "mAllowColoring")
        if VanillaFicsitWall:
            vw = unreal.get_default_object(VanillaFicsitWall)
            for prop in ("m_swatch_group", "m_default_swatch_customization_override"):
                v = getp(vw, prop)
                log("  %s: game wall %s %s = %s" % (name, VanillaFicsitWall.get_name(), prop, v))
                if v or prop == "m_default_swatch_customization_override":
                    setp(c, v, prop)
    if name in BEAMS_MENU:
        # The game's beam it bends (mesh and materials read at run time), paintable with that beam's swatches.
        game_beam = BEAM_GAME[name][0]
        setp(c, game_beam, "m_game_beam_class", "mGameBeamClass")
        if name == "CurvedBeam_Painted":
            bake_beam_mesh(c, "/Game/FactoryGame/Buildable/Building/Pillars/Mesh/SM_BeamPainted_01")
        setp(c, True, "allow_coloring", "m_allow_coloring", "mAllowColoring")
        if game_beam:
            sd = unreal.get_default_object(game_beam)
            for prop in ("m_swatch_group", "m_default_swatch_customization_override"):
                v = getp(sd, prop)
                log("  %s: game %s %s = %s" % (name, game_beam.get_name(), prop, v))
                if v or prop == "m_default_swatch_customization_override":
                    setp(c, v, prop)
    if name == "Fence_GuardRail":
        # The beam has the game's H-beam material: paintable with swatches like the game's beams.
        setp(c, True, "allow_coloring", "m_allow_coloring", "mAllowColoring")
        src = VanillaBeam or VanillaSteelWall
        if src:
            sd = unreal.get_default_object(src)
            for prop in ("m_swatch_group", "m_default_swatch_customization_override"):
                v = getp(sd, prop)
                log("  %s: game %s %s = %s" % (name, src.get_name(), prop, v))
                if v or prop == "m_default_swatch_customization_override":
                    setp(c, v, prop)
    finish(b)
    if name in FENCE_WALLS:
        fence_wall_classes[name] = b.generated_class()

    d = make_bp("Buildables", "Desc_" + name, BuildingDescriptor)
    dc = cdo(d)
    setp(dc, b.generated_class(), "m_buildable_class", "mBuildableClass")
    setp(dc, text(display, name + ".Name"), "m_display_name", "mDisplayName")
    setp(dc, text(desc, name + ".Desc"), "m_description", "mDescription")
    # Build menu order: the order of TOOLS (roads 1 to 4 wide first).
    setp(dc, float(MENU_ORDER.get(name, 50)), "m_menu_priority", "mMenuPriority")
    tool_subcat = {"road": edit_road_subcat, "fence": edit_fence_subcat}.get(ROAD_TOOLS_MENU.get(name))
    if name in MARKING_TOOLS:
        # No build menu entry: the Road Lines options paint it. Clear what an earlier run set.
        setp(dc, None, "m_category", "mCategory", "m_build_menu_category")
        setp(dc, [], "m_sub_categories", "mSubCategories")
    elif tool_subcat and road_tools_cat:
        setp(dc, road_tools_cat, "m_category", "mCategory", "m_build_menu_category")
        setp(dc, [tool_subcat], "m_sub_categories", "mSubCategories")
    elif name in BEAMS_MENU and road_tools_cat and beam_subcat:
        setp(dc, road_tools_cat, "m_category", "mCategory", "m_build_menu_category")
        setp(dc, [beam_subcat], "m_sub_categories", "mSubCategories")
    elif name in WALLS_MENU and road_tools_cat and wall_subcat:
        setp(dc, road_tools_cat, "m_category", "mCategory", "m_build_menu_category")
        setp(dc, [wall_subcat], "m_sub_categories", "mSubCategories")
    else:
        if road_tools_cat or VehicleCat:
            setp(dc, road_tools_cat or VehicleCat, "m_category", "mCategory", "m_build_menu_category")
        if subcat or VehiclePathSubCat:
            setp(dc, [subcat or VehiclePathSubCat], "m_sub_categories", "mSubCategories")
    own = tool_icon(name)  # stylised isometric icon from Tools/Icons, else a borrowed game icon
    small_icon = own or icons[0]
    big_icon = own or icons[1]
    if small_icon:
        setp(dc, small_icon, "m_small_icon", "mSmallIcon")
    if big_icon:
        setp(dc, big_icon, "m_persistent_big_icon", "mPersistentBigIcon", "m_big_icon")
    finish(d)

    r = make_bp("Unlocks", "Recipe_" + name, Recipe)
    rc = cdo(r)
    setp(rc, text(display, name + ".Name"), "m_display_name", "mDisplayName")
    setp(rc, [item_amount(d.generated_class(), 1)], "m_product", "mProduct")
    setp(rc, [item_amount(cls, amt) for cls, amt in cost if cls], "m_ingredients", "mIngredients")
    if BuildGun:
        ok = setp(rc, [BuildGun], "m_produced_in", "mProducedIn")
        if not ok:
            setp(rc, [unreal.SoftClassPath(BuildGun.get_path_name())], "m_produced_in", "mProducedIn")
    finish(r)
    tool_recipe_classes[name] = r.generated_class()
    tool_classes[name] = b.generated_class()
    if name in FENCE_WALLS:
        fence_wall_recipes[name] = r.generated_class()
    if name in WALLS_MENU:
        # Fence walls are never in the Road Maker milestone: FICSIT unlocks with Base Building,
        # concrete and steel with the game's concrete / steel wall materials (AWESOME Shop), the
        # steel mesh wall with Tier 3 Basic Steel Production.
        if name in ("FenceWall_Ficsit", "FenceWall_FicsitLow") and base_building:
            wall_recipes.append(r.generated_class())
        if name == "Fence_GridTall" and basic_steel:
            recipe_unlocked_by[r.generated_class()] = basic_steel
        if name in ("FenceWall_Sign", "FenceWall_SignLow"):
            recipes.append(r.generated_class())  # with the Road Maker milestone
    elif name not in MARKING_TOOLS:
        recipes.append(r.generated_class())

# ---------------------------------------------------------------------------------------------
# Customizer: "Road Lines" tab with Sidelines and Lanes
# ---------------------------------------------------------------------------------------------
log("== Road Lines (customizer) ==")
def icon(name):
    try:
        return unreal.load_asset("%s/Icons/T_RoadLines_%s.T_RoadLines_%s" % (ROOT, name, name))
    except Exception:
        return None

# Flat brush icon for the tab: the game's own UI brush / paint icon. Only UI textures count
# (names with Icon / UI / TXUI), never world textures like "TX_Toothbrush".
brush_tex = None
candidates = []
for a in game_assets():
    n = str(a.asset_name)
    low = n.lower()
    if str(a.asset_class_path.asset_name) != "Texture2D":
        continue
    if ("brush" in low or "paint" in low or "customiz" in low) and "tooth" not in low and (
            "icon" in low or "ui" in low.split("_") or low.startswith("txui") or "/interface/" in str(a.package_name).lower()):
        candidates.append(a)
candidates.sort(key=lambda a: (0 if "brush" in str(a.asset_name).lower() else 1, len(str(a.asset_name))))
log("  tab icon candidates: " + ", ".join(str(c.asset_name) for c in candidates[:15]))
if candidates:
    brush_tex = candidates[0].get_asset()
    log("  tab icon: " + str(candidates[0].asset_name))
else:
    brush_tex = icon("Lanes2Dashed")
    log("  tab icon: no brush texture found, using a road icon")

CustCategory = native_class("FGCustomizerCategory")
CustSubCategory = native_class("FGCustomizerSubCategory")
# The customizer menu updates its tiles per tab type; a tab derived from the game's Materials
# category (CC_Material) gets material-style tiles (with icons) while keeping its own name and icon.
MaterialTab = load_game_class("CC_Material")
log("  tab parent: " + ("CC_Material" if MaterialTab else "FGCustomizerCategory (CC_Material not found)"))
cat = make_bp("Customization", "CustCat_RoadLines", MaterialTab or CustCategory)
if MaterialTab:
    try:
        unreal.BlueprintEditorLibrary.reparent_blueprint(cat, MaterialTab)
    except Exception as e:
        log("  ! tab reparent failed: %s" % e)
setp(cdo(cat), text("Road Lines", "Customizer.RoadLines"), "m_display_name", "mDisplayName")
setp(cdo(cat), 50.0, "m_menu_priority", "mMenuPriority")
if brush_tex:
    brush = unreal.SlateBrush()
    brush.set_editor_property("resource_object", brush_tex)
    setp(cdo(cat), brush, "m_category_icon", "mCategoryIcon")
finish(cat)

subcats = {}
for i, (key, display) in enumerate((("Sidelines", "Sidelines"), ("Lanes", "Lanes"), ("Markings", "Markings"))):
    sc = make_bp("Customization", "CustSub_RoadLines_" + key, CustSubCategory)
    setp(cdo(sc), text(display, "Customizer." + key), "m_display_name", "mDisplayName")
    setp(cdo(sc), float(i), "m_menu_priority", "mMenuPriority")
    finish(sc)
    subcats[key] = sc.generated_class()

# Produced-in for customization recipes: copy it from one of the game's own.
cust_produced_in = None
for a in game_assets():
    n = str(a.asset_name)
    if n.startswith("Recipe_Swatch") or n.startswith("Recipe_Pattern"):
        try:
            d = unreal.get_default_object(a.get_asset().generated_class())
            cust_produced_in = getp(d, "m_produced_in", "mProducedIn")
            log("  produced-in copied from " + n)
            break
        except Exception:
            continue

LineDesc = native_class("RMRoadLineDescriptor")
CustRecipe = native_class("FGCustomizationRecipe")
OPTIONS = [
    # key, subcategory, display, side-line option?, side lines, lanes, continuous
    ("SidesOff", "Sidelines", "Sidelines off", True, False, 0, False),
    ("SidesOn", "Sidelines", "Sidelines on", True, True, 0, False),
    ("Lanes1", "Lanes", "1 lane (no lines)", False, True, 1, False),
    ("Lanes2Dashed", "Lanes", "2 lanes, dashed", False, True, 2, False),
    ("Lanes2Solid", "Lanes", "2 lanes, continuous", False, True, 2, True),
    ("Lanes3Dashed", "Lanes", "3 lanes, dashed", False, True, 3, False),
    ("Lanes3Solid", "Lanes", "3 lanes, continuous", False, True, 3, True),
    ("Lanes4Dashed", "Lanes", "4 lanes, dashed", False, True, 4, False),
    ("Lanes4Solid", "Lanes", "4 lanes, continuous", False, True, 4, True),
]
for i, (key, sub, display, is_side, sides, lanes, continuous) in enumerate(OPTIONS):
    d = make_bp("Customization", "RoadLines_" + key, LineDesc)
    c = cdo(d)
    setp(c, text(display, "RoadLines." + key), "m_display_name", "mDisplayName")
    setp(c, text("Road Lines: " + display + (". Aim at a road or intersection and apply." if is_side else ". Aim at a road and apply."), "RoadLines." + key + ".Desc"), "m_description", "mDescription")
    setp(c, cat.generated_class(), "m_category", "mCategory")
    setp(c, [subcats[sub]], "m_sub_categories", "mSubCategories")
    setp(c, float(i), "m_menu_priority", "mMenuPriority")
    setp(c, [RMBuildableRoad, RMBuildableIntersection] if is_side else [RMBuildableRoad], "m_valid_buildables", "mValidBuildables")
    setp(c, 9100 + i, "id", "ID")
    tex = icon(key)
    if tex:
        setp(c, tex, "m_icon", "mIcon")
        setp(c, tex, "m_small_icon", "mSmallIcon")
        setp(c, tex, "m_persistent_big_icon", "mPersistentBigIcon")
    setp(c, is_side, "m_is_side_line_option", "mIsSideLineOption")
    # Not a physical item (keeps it out of item lists such as creative mode's "give items").
    rf = getattr(unreal, "ResourceForm", None)
    if rf is not None and hasattr(rf, "RF_INVALID"):
        setp(c, rf.RF_INVALID, "m_form", "mForm")
    setp(c, sides, "m_side_lines", "mSideLines")
    setp(c, max(lanes, 1), "m_lanes", "mLanes")
    setp(c, continuous, "m_continuous", "mContinuous")
    finish(d)

    r = make_bp("Customization", "Recipe_RoadLines_" + key, CustRecipe)
    rc = cdo(r)
    setp(rc, text(display, "RoadLines." + key), "m_display_name", "mDisplayName")
    setp(rc, d.generated_class(), "m_customization_desc", "mCustomizationDesc")
    setp(rc, [item_amount(d.generated_class(), 1)], "m_product", "mProduct")
    if cust_produced_in:
        setp(rc, cust_produced_in, "m_produced_in", "mProducedIn")
    finish(r)
    recipes.append(r.generated_class())


# Markings (arrows, digits): picked here, painted on the aimed lane with the click, wheel = variant.
MARKING_OPTIONS = [
    # key, icon, display, tool entry (the buildable), kind, size
    ("MarkArrow", "MarkArrow", "Lane Arrow", "LaneArrow", "ARROW", 1.0, 9130),
    ("MarkNumber", "MarkNumber", "Lane Number", "LaneNumber", "DIGIT", 1.0, 9131),
    ("MarkVehicle", "MarkVehicle", "Lane Vehicle", "LaneVehicle", "VEHICLE", 1.0, 9132),
    ("MarkText", "MarkText", "Lane Text", "LaneText", "TEXT", 1.0, 9133),
]
for i, (key, icon_name, display, tool, kind, size, ident) in enumerate(MARKING_OPTIONS):
    d = make_bp("Customization", "RoadLines_" + key, LineDesc)
    c = cdo(d)
    setp(c, text(display, "RoadLines." + key), "m_display_name", "mDisplayName")
    what = {"ARROW": "an arrow", "DIGIT": "a single digit (0 to 9)", "VEHICLE": "a vehicle's map icon (Tractor, Truck, Explorer, Factory Cart or Cyberwagon)", "TEXT": ""}[kind]
    pick = {"ARROW": "arrow", "DIGIT": "digit", "VEHICLE": "vehicle", "TEXT": ""}[kind]
    big = ""
    if kind == "TEXT":
        desc = ("Paints text down a lane of a road, one upright character after another, read from top to bottom looking down the lane "
                "(the first character is the farthest); any language. Picking it opens a box to write the text (R opens it again). "
                "Aim at a road: the ghost shows the text in the middle of the lane you aim at; the click paints it. It takes the colour "
                "of the road's lane lines (the cyberpunk road's glow too). A paint job: to change it, dismantle it and paint it again; "
                "middle click on painted text copies it.")
    else:
        desc = ("Paints " + what + " on a lane of a road. Aim at a road: the ghost shows it in the middle of the lane you aim at, pointing the way you look along the road. The mouse wheel picks the " + pick + ", the click paints it." + big + " It takes the colour of the road's lane lines (the cyberpunk road's glow too); repaint it with a colour, or change its look in the Material tab. Dismantle it like any building.")
    setp(c, text(desc, "RoadLines." + key + ".Desc"), "m_description", "mDescription")
    setp(c, cat.generated_class(), "m_category", "mCategory")
    setp(c, [subcats["Markings"]], "m_sub_categories", "mSubCategories")
    setp(c, float(i), "m_menu_priority", "mMenuPriority")
    setp(c, [RMBuildableRoad], "m_valid_buildables", "mValidBuildables")
    setp(c, ident, "id", "ID")
    tex = icon(icon_name)
    if tex:
        setp(c, tex, "m_icon", "mIcon")
        setp(c, tex, "m_small_icon", "mSmallIcon")
        setp(c, tex, "m_persistent_big_icon", "mPersistentBigIcon")
    rf = getattr(unreal, "ResourceForm", None)
    if rf is not None and hasattr(rf, "RF_INVALID"):
        setp(c, rf.RF_INVALID, "m_form", "mForm")
    setp(c, True, "m_is_marking", "mIsMarking")
    setp(c, getattr(MarkingKindEnum, kind, kind) if MarkingKindEnum is not None else kind, "m_marking_kind", "mMarkingKind")
    setp(c, size, "m_marking_size", "mMarkingSize")
    setp(c, tool_classes.get(tool), "m_marking_class", "mMarkingClass")
    setp(c, tool_recipe_classes.get(tool), "m_marking_recipe", "mMarkingRecipe")
    finish(d)

    r = make_bp("Customization", "Recipe_RoadLines_" + key, CustRecipe)
    rc = cdo(r)
    setp(rc, text(display, "RoadLines." + key), "m_display_name", "mDisplayName")
    setp(rc, d.generated_class(), "m_customization_desc", "mCustomizationDesc")
    setp(rc, [item_amount(d.generated_class(), 1)], "m_product", "mProduct")
    if cust_produced_in:
        setp(rc, cust_produced_in, "m_produced_in", "mProducedIn")
    finish(r)
    recipes.append(r.generated_class())


# ---------------------------------------------------------------------------------------------
# Customizer Material tab: "Roads" section with Asphalt / Concrete / Cyberpunk
# ---------------------------------------------------------------------------------------------
log("== Road materials (customizer) ==")
MaterialDescBase = native_class("FGFactoryCustomizationDescriptor_Material", "FGFactoryCustomizationDescriptorMaterial")
roads_sub = make_bp("Customization", "CustSub_Material_Roads", CustSubCategory)
setp(cdo(roads_sub), text("Roads", "Customizer.Roads"), "m_display_name", "mDisplayName")
setp(cdo(roads_sub), 50.0, "m_menu_priority", "mMenuPriority")
finish(roads_sub)
road_material_descs = []
ROAD_MATERIALS = [
    ("Asphalt", "Asphalt", "Dark asphalt with lane markings. The default look of roads and intersections.", 9200),
    ("Concrete", "Concrete Blocks", "Light concrete blocks. Lane markings stay in the road's line colours.", 9201),
    ("Cyber", "Cyberpunk", "Matte plastic with circuit-board grooves in the primary colour. The lane lines glow in the secondary colour.", 9202),
]
if MaterialDescBase and MaterialTab:
    for i, (key, display, desc, ident) in enumerate(ROAD_MATERIALS):
        md = make_bp("Customization", "MaterialDesc_Road_" + key, MaterialDescBase)
        mc = cdo(md)
        setp(mc, text(display, "RoadMaterial." + key), "m_display_name", "mDisplayName")
        setp(mc, text(desc, "RoadMaterial." + key + ".Desc"), "m_description", "mDescription")
        setp(mc, MaterialTab, "m_category", "mCategory")
        setp(mc, [roads_sub.generated_class()], "m_sub_categories", "mSubCategories")
        setp(mc, float(i), "m_menu_priority", "mMenuPriority")
        setp(mc, [RMBuildableRoad, RMBuildableIntersection, RMBuildableFill, RMBuildableMarking], "m_valid_buildables", "mValidBuildables")
        setp(mc, ident, "id", "ID")
        try:
            tex = unreal.load_asset("%s/Icons/T_Icon_RoadMat_%s.T_Icon_RoadMat_%s" % (ROOT, key, key))
        except Exception:
            tex = None
        if tex:
            for prop in (("m_icon", "mIcon"), ("m_small_icon", "mSmallIcon"), ("m_persistent_big_icon", "mPersistentBigIcon")):
                setp(mc, tex, *prop)
        rf = getattr(unreal, "ResourceForm", None)
        if rf is not None and hasattr(rf, "RF_INVALID"):
            setp(mc, rf.RF_INVALID, "m_form", "mForm")
        finish(md)

        r = make_bp("Customization", "Recipe_MaterialDesc_Road_" + key, CustRecipe)
        rc = cdo(r)
        setp(rc, text(display, "RoadMaterial." + key), "m_display_name", "mDisplayName")
        setp(rc, md.generated_class(), "m_customization_desc", "mCustomizationDesc")
        setp(rc, [item_amount(md.generated_class(), 1)], "m_product", "mProduct")
        if cust_produced_in:
            setp(rc, cust_produced_in, "m_produced_in", "mProducedIn")
        finish(r)
        recipes.append(r.generated_class())
        road_material_descs.append(md.generated_class())
else:
    log("  ! material descriptor class or CC_Material not found: road looks not in the Material tab")


def make_schematic(name, display, recipe_list):
    log("== " + name + " ==")
    bp = make_bp("Unlocks", name, Schematic)
    c = cdo(bp)
    setp(c, text(display, "Schematic." + name), "m_display_name", "mDisplayName")
    setp(c, 1, "m_tech_tier", "mTechTier")
    st = getattr(unreal, "SchematicType", None)
    if st is not None:
        for n in ("EST_MILESTONE", "MILESTONE"):
            if hasattr(st, n):
                setp(c, getattr(st, n), "m_type", "mType")
                break
    if Desc_IronPlate:
        setp(c, [item_amount(Desc_IronPlate, 1)], "m_cost", "mCost")
    if UnlockRecipe:
        try:
            unlock = unreal.new_object(UnlockRecipe, outer=c)
            setp(unlock, recipe_list, "m_recipes", "mRecipes")
            setp(c, [unlock], "m_unlocks", "mUnlocks")
        except Exception as e:
            log("  ! could not create recipe unlock: %s" % e)
    finish(bp)
    return bp


sch = make_schematic("Schematic_RoadMaker", "Road Maker", recipes)

log("== Game world module ==")
RMWorldModule = native_class("RMGameWorldModule") or GameWorldModule
gwm = make_bp("", "RootGameWorld_RoadMaker", RMWorldModule)
# Existing asset made from the plain GameWorldModule: move it onto the Road Maker module class.
try:
    unreal.BlueprintEditorLibrary.reparent_blueprint(gwm, RMWorldModule)
    log("  parent class set")
except Exception as e:
    log("  ! reparent failed: %s" % e)
g = cdo(gwm)
setp(g, True, "root_module", "b_root_module", "bRootModule")
setp(g, [sch.generated_class()], "m_schematics", "mSchematics")
if light_swatch:
    setp(g, light_swatch, "m_default_road_swatch", "mDefaultRoadSwatch")
# Each fence wall knows the recipe of every look (cost of switching in the customizer).
for wname, wcls in fence_wall_classes.items():
    looks = LOW_LOOKS if wname in LOW_LOOKS else TALL_LOOKS
    look_recipes = [fence_wall_recipes.get(n) for n in looks]
    wbp = unreal.load_asset("%s/Buildables/Build_%s.Build_%s" % (ROOT, wname, wname))
    look_classes = [fence_wall_classes.get(n) for n in looks]
    if wbp and all(look_recipes):
        setp(cdo(wbp), look_recipes, "m_wall_look_recipes", "mWallLookRecipes")
        if all(look_classes):
            setp(cdo(wbp), look_classes, "m_wall_look_classes", "mWallLookClasses")
        finish(wbp)

# Road looks of the Material tab: descriptors, and the recipe of each road piece (cost of switching).
if road_material_descs:
    setp(g, road_material_descs, "m_road_material_descs", "mRoadMaterialDescs")
    rmap = {}
    for n in ("Road_1x", "Road_2x", "Road_3x", "Road_4x", "RoadIntersection", "RoadFill", "WalkingPath_2m", "WalkingPath_4m"):
        if n in tool_classes and n in tool_recipe_classes:
            rmap[tool_classes[n]] = tool_recipe_classes[n]
    try:
        g.set_editor_property("m_road_buildable_recipes", rmap)
        log("  road materials: %d descriptors, %d road pieces" % (len(road_material_descs), len(rmap)))
    except Exception as e:
        log("  ! road buildable recipes: %s" % e)

# Concrete and steel fence walls unlock with the game's concrete / steel wall materials.
alongside = {}
for game_recipe, variant in (("Recipe_Material_Wall_Concrete", "FenceWall_Concrete"), ("Recipe_Material_Wall_Concrete", "FenceWall_ConcreteLow"),
                             ("Recipe_Material_Wall_Steel", "FenceWall_Steel"), ("Recipe_Material_Wall_Steel", "FenceWall_SteelLow")):
    gr = load_game_class(game_recipe)
    if gr and variant in fence_wall_recipes:
        alongside[fence_wall_recipes[variant]] = gr  # our recipe -> the game recipe it unlocks with
        log("  %s unlocks with %s" % (variant, game_recipe))
try:
    g.set_editor_property("m_unlock_alongside", alongside)
except Exception as e:
    log("  ! unlock alongside: %s" % e)

# Customizer Material tab: each game wall material swaps any fence wall to the variant in it.
setp(g, list(fence_wall_classes.values()), "m_fence_wall_variants", "mFenceWallVariants")
mat_map = {}
for desc_name, variant in (("MaterialDesc_Wall_Concrete", "FenceWall_Concrete"), ("MaterialDesc_Wall_Orange", "FenceWall_Ficsit"),
                           ("MaterialDesc_Wall_Steel", "FenceWall_Steel")):
    dcls = load_game_class(desc_name)
    if dcls and variant in fence_wall_recipes:
        mat_map[dcls] = fence_wall_recipes[variant]
        log("  material %s -> Recipe_%s" % (desc_name, variant))
try:
    g.set_editor_property("m_fence_wall_material_recipes", mat_map)
except Exception as e:
    log("  ! fence wall material map: %s" % e)
try:
    g.set_editor_property("m_recipe_unlocked_by", recipe_unlocked_by)
    log("  steel mesh fence wall unlocks with %s" % (basic_steel.get_name() if basic_steel else "nothing"))
except Exception as e:
    log("  ! recipe unlocked by: %s" % e)
if base_building:
    setp(g, base_building, "m_extra_recipes_schematic", "mExtraRecipesSchematic")
    setp(g, wall_recipes, "m_extra_recipes", "mExtraRecipes")
    log("  fence wall recipes unlock with " + str(base_building.get_name()))
finish(gwm)

if string_table() is not None:
    eal.save_loaded_asset(string_table(), only_if_is_dirty=False)
    log("  string table saved")
log("DONE")
_log.close()
