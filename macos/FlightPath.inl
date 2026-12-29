// The projectile preview's flight check, in the form Lua/Libs/ClientNavigation.inl calls it on Windows. Read in
// ecl::spell_preview::PreviewSystem::UpdateProjectileAndThrowPaths (4.1.1.7854485), which works out the game's own
// trajectory line. The steps, their order and the data they share are those of Windows; what differs is how
// arguments travel and which small functions became part of their callers. Part of Bindings.cpp.

struct GameArray { void* Data; uint32_t Capacity; uint32_t Size; };
constexpr uint64_t NoEntity = 0xffc0000000000000ull;

bool IsNoPosition(Vector const& p)
{
    auto unset = [](float c) { return std::abs(c - FLT_MAX) < FLT_EPSILON; };
    return unset(p.X) && unset(p.Y) && unset(p.Z);
}

float SquaredDistance(Vector const& a, Vector const& b)
{
    auto x = a.X - b.X, y = a.Y - b.Y, z = a.Z - b.Z;
    return x * x + y * y + z * z;
}

// The last argument is an optional of two bytes: the value and whether there is one.
using TargetPositionProc = Vector (void const* target, void* view, Vector const* fallback, uint64_t spellType);
TargetPositionProc* GetTargetPosition{ nullptr };

Vector* TargetPosition(Vector* out, void* world, void const* target, uint8_t spellType, Vector const* fallback)
{
    *out = GetTargetPosition(target, &world, fallback, 0x100u | spellType);
    return out;
}

using SourcePositionProc = void (void* out, void* view, void* const* row, void* spell, uint8_t spellType, void const* aim);
SourcePositionProc* GetProjectileSourcePosition{ nullptr };

void* LaunchPosition(void* out, void* view, void* const* row, void* spell, uint8_t const* spellType, void const* aim)
{
    // The row of the cast: there the caster's handle stands first and the targeting third, on Windows the other way round.
    void* own[7] = { row[2], row[3], row[0], row[1], nullptr, nullptr, nullptr };
    GetProjectileSourcePosition(out, view, own, spell, *spellType, aim);
    return out;
}

using ObjectSizeProc = uint8_t const* (void* world, uint64_t entity);
ObjectSizeProc* GetObjectSizeComponent{ nullptr };

uint8_t ObjectSize(void** view, uint64_t const* entity)
{
    auto size = GetObjectSizeComponent(view[0], *entity);
    return size ? *size : 2;
}

using TrajectoriesProc = void (void* names, void const* spell, int32_t target, int32_t targets, int32_t projectile,
    void const* launchBase, void const* aim, void const* rules);
TrajectoriesProc* GetTrajectories{ nullptr };

void* Trajectories(void const* spell, void* names, int32_t target, int32_t targets, int32_t projectile, void const* launchBase,
    void const* aim, void const* rules)
{
    GetTrajectories(names, spell, target, targets, projectile, launchBase, aim, rules);
    return names;
}

void* ProjectileTemplateByName(GlobalTemplateManager const* manager, FixedString const* name)
{
    auto bank = CurrentTemplateBank(manager);
    auto found = bank ? bank->Templates.try_get(*name) : nullptr;
    return found && *found && (*found)->GetTemplateType() == GFS.strprojectile ? *found : nullptr;
}

using AdjustProc = Vector (void const* grid, void const* launch, void const* aim, float tolerance, float* allowed);
AdjustProc* AdjustFloorPosition{ nullptr };

Vector* AdjustAim(Vector* out, void const* grid, void const* launch, void const* aim, float tolerance, float* allowed)
{
    *out = AdjustFloorPosition(grid, launch, aim, tolerance, allowed);
    return out;
}

// The result holds the component's address, or at +0x30 the reason why there is none.
using SingletonProc = void (void* found, void* view);
SingletonProc* FindRelations{ nullptr };

void* Relations(void* view)
{
    alignas(16) uint8_t found[0x40]{};
    FindRelations(found, view);
    return found[0x30] == 0 ? *reinterpret_cast<void**>(found) : nullptr;
}

using PathSettingsProc = void (void* settings, void const* projectile);
PathSettingsProc* ToPathSettings{ nullptr };

void* PathSettings(void* settings, void const* projectile)
{
    ToPathSettings(settings, projectile);
    return settings;
}

using ClosestTileProc = bool (void const* grid, void const* place, AiTilePos* tile, bool, bool);
ClosestTileProc* ToClosestTilePos{ nullptr };

uint64_t* TileFlags(AiGrid const* grid, uint64_t* flags, glm::vec3 const* position)
{
    *flags = 0;
    AiTilePos at{ 0x7fff, 0x7fff, -1 };
    auto place = AiGrid::ToWorldPos(*position);
    if (ToClosestTilePos(grid, &place, &at, false, false) && at.SubgridId != -1)
        if (auto tile = grid->GetTileAt(at)) *flags = tile->Flags.Flags;
    return flags;
}

// Whether the entity is an item, a change of this frame included.
using CacheChangeProc = void** (void const* cache, uint64_t entity, uint64_t component);
CacheChangeProc* GetCacheChange{ nullptr };
int32_t* ItemComponentIndex{ nullptr };

uint8_t IsItem(ecs::EntityWorld* world, uint64_t const* entity)
{
    auto component = (uint16_t)(*ItemComponentIndex & 0x7fff);
    if (auto change = GetCacheChange(world->Cache, *entity, component)) return *change != nullptr;
    auto storage = world->GetEntityStorage(EntityHandle{ *entity });
    return storage && storage->HasComponent(ecs::ComponentTypeIndex{ component });
}

// ecl::projectile::HitCheckData and eoc::projectile::HitCheckResult.
struct FlightQuery
{
    void* Cover; void* Factions; void* Relations; void* Context;
    Vector From, To;
    uint64_t Caster, Target, Target2;
    uint8_t Flags, Size, Unused[2];
    float Radius;
    uint8_t Body, Always, Unused2[6];
};
struct FlightHit { uint64_t Entity{ NoEntity }; Vector Position{ FLT_MAX, FLT_MAX, FLT_MAX }; Vector Ground{ FLT_MAX, FLT_MAX, FLT_MAX }; };
static_assert(offsetof(FlightQuery, Caster) == 0x38 && offsetof(FlightQuery, Radius) == 0x54 && sizeof(FlightQuery) == 0x60 && sizeof(FlightHit) == 0x20);

// eoc::PathPreviewer
struct Previewer { void* Table; void* Mover; void* Points; uint64_t Count; uint64_t Samples; };

using PreviewerInitProc = void (Previewer* self, void const* settings, uint64_t samples);
using GatherProc = void (GameArray* points, Previewer* self, void const* from, void const* to);
using PreviewerEndProc = void (Previewer* self);
using HitProc = bool (FlightQuery const* query, FlightHit* hit);
using SneakingProc = bool (void* world, uint64_t entity);
using ChasmProc = bool (void const* grid, void const* position);
PreviewerInitProc* InitPreviewer{ nullptr };
GatherProc* GatherPositions{ nullptr };
PreviewerEndProc* EndPreviewer{ nullptr };
HitProc* CheckHit{ nullptr };
SneakingProc* IsSneakingOrInvisible{ nullptr };
void* PreviewerTable{ nullptr };

// Whether a projectile of this template would arrive: the game asks it when a spell offers several and takes the
// first that does. Part of its caller there (+0x15f8 to +0x2004). The path is walked from the aim back to the launch.
bool CheckProjectileTemplate(void** view, EoCLevel* level, void* resources, void* context, uint64_t const* caster, Vector const* launch,
    Vector const* aim, uint64_t const* target, uint64_t const* target2, stats::SpellPrototype const* spell, ProjectileTemplate const* projectile,
    void*, float radius, uint8_t size, void const*)
{
    alignas(16) uint8_t settings[0x60]{};
    ToPathSettings(settings, projectile);
    if (settings[0x4c] == 2) if (auto id = *reinterpret_cast<uint32_t const*>(settings + 0x44); id != FixedStringBase::NullIndex) FixedString::StaticDecRef(id);
    settings[0x4c] = 0;
    if (settings[0x38] == 2) return true; // a path that is searched on the ground is not checked here
    if (IsNoPosition(*launch) || IsNoPosition(*aim) || !level->AiGrid) return false;

    Previewer previewer{ PreviewerTable };
    InitPreviewer(&previewer, settings, 10);
    GameArray points{};
    GatherPositions(&points, &previewer, launch, aim);
    float allowed = 0.5f;
    auto goal = AdjustFloorPosition(level->AiGrid, launch, aim, 0.5f, &allowed);

    auto type = GetSpellType((int32_t)spell->SpellTypeId);
    bool jump = ((uint64_t)spell->SpellFlags & (uint64_t)SpellFlags::IsJump) != 0, strike = type == 0xb;
    auto ignoreRoof = reinterpret_cast<uint8_t const*>(projectile)[offsetof(ProjectileTemplate, IgnoreRoof)];
    auto& symbols = GetStaticSymbols();
    using FactionsProc = void* (void* resources);
    FlightQuery query{ level->CoverManager, ((FactionsProc*)symbols.eoc__GuidResources__GetFactionContainer)(resources), Relations(view), context,
        goal, goal, *caster, *target, *target2, (uint8_t)((type != 3 || jump ? 4 : 0) | (ignoreRoof ? 2 : 0)), size, {}, radius,
        (uint8_t)(jump || strike), 1, {} };

    bool interrupted = false, reached = false;
    uint64_t hitEntity = NoEntity;
    auto end = goal;
    bool aimsAtEntity = (*target >> 54) <= 0x40 && *target != NoEntity;
    auto first = static_cast<Vector const*>(points.Data);
    if (points.Size >= 3) for (auto point = first; point != first + points.Size && !interrupted; ++point) {
        query.To = query.From;
        query.From = *point;
        FlightHit hit;
        if (!CheckHit(&query, &hit)) continue;
        if (IsSneakingOrInvisible(view[0], *target)) {
            query.Flags |= 1;
            hit = FlightHit();
            auto again = CheckHit(&query, &hit);
            query.Flags &= ~1;
            if (!again) continue;
        }
        if (aimsAtEntity) {
            // Something else in the way counts only once the target itself was met, that is, before it in flight.
            if (hit.Entity != *target && reached) interrupted = true;
            reached |= hit.Entity == *target;
            hitEntity = hit.Entity;
            end = hit.Position;
        } else if (SquaredDistance(hit.Position, goal) > allowed * allowed) {
            uint64_t flags = 0;
            glm::vec3 ground{ hit.Ground.X, hit.Ground.Y, hit.Ground.Z };
            auto chasm = ((ChasmProc*)symbols.eoc__AiGrid__IsNearChasm)(level->AiGrid, aim);
            if (!chasm || !(*TileFlags(static_cast<AiGrid const*>(level->AiGrid), &flags, &ground) >> 54 & 1)) interrupted = true;
        }
    }
    if (hitEntity != *target) interrupted = SquaredDistance(end, goal) > std::min(allowed, 0.1f);
    if (points.Data) Deallocate(points.Data);
    EndPreviewer(&previewer);
    return !interrupted;
}

void BindFlightPath(StaticSymbols& symbols)
{
    if (GetTargetPosition) symbols.eoc__spell_cast__BaseTarget__GetTargetPosition = (void*)&TargetPosition;
    if (GetProjectileSourcePosition) symbols.ecl__SpellPreview__GetLaunchPosition = (void*)&LaunchPosition;
    if (GetObjectSizeComponent) symbols.eoc__GetObjectSize = (void*)&ObjectSize;
    if (GetTrajectories) symbols.eoc__SpellPrototype__GetTrajectories = (void*)&Trajectories;
    symbols.eoc__TemplateBank__GetProjectileTemplate = (void*)&ProjectileTemplateByName;
    if (AdjustFloorPosition) symbols.eoc__AdjustProjectileAim = (void*)&AdjustAim;
    if (FindRelations) symbols.eoc__ProjectileQuery__GetSingleton = (void*)&Relations;
    if (ToPathSettings) symbols.eoc__ProjectileTrajectory__InitDescription = (void*)&PathSettings;
    if (ToClosestTilePos) symbols.eoc__AiGrid__GetTileFlags = (void*)&TileFlags;
    if (GetCacheChange && ItemComponentIndex) symbols.eoc__CanBlockProjectiles = (void*)&IsItem;
    if (auto table = static_cast<uint8_t*>(Symbol("__ZTVN3eoc13PathPreviewerE"))) symbols.eoc__ProjectileTrajectory__VMT = PreviewerTable = table + 16;
    if (PreviewerTable && InitPreviewer && GatherPositions && EndPreviewer && CheckHit && IsSneakingOrInvisible && ToPathSettings
        && AdjustFloorPosition && FindRelations && ToClosestTilePos && symbols.eoc__AiGrid__IsNearChasm)
        symbols.ecl__SpellPreview__CheckProjectileTemplate = (void*)&CheckProjectileTemplate;
}
