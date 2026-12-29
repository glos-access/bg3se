// The game's checks behind the target preview, in the form Lua/Libs/ClientNavigation.inl calls them on Windows.
// The Mac program passes some arguments differently: three floats travel in registers, an optional value by
// value, and results of local functions through the first register. Read in ecl::CharacterTask_Spell::GetTaskInfo
// (4.1.1.7854485), which fills the game's own hit chance panel. Part of Bindings.cpp.

struct Vector { float X, Y, Z; };
struct OptionalHandle { uint64_t Handle; bool Has; };
struct OptionalVector { Vector Position; bool Has; };
struct SightFlags { uint16_t Value; }; // takes eight bytes of the stack there
static_assert(sizeof(OptionalHandle) == 16 && sizeof(OptionalVector) == 16);

using ContextInitProc = void (void* context, uint64_t source, uint64_t sourceProxy, uint64_t target, uint64_t targetProxy,
    Vector sourcePosition, Vector targetPosition, void* hit, void* attack, int32_t statusEvent, uint64_t const* usedItem,
    FixedString const* statusId, uint8_t statusRemoveCause, void* unknown, uint8_t checkedAbility, uint8_t checkedSkill);
ContextInitProc* InitContextData{ nullptr };

void* InitConditionContext(void* context, uint64_t source, uint64_t sourceProxy, uint64_t target, uint64_t targetProxy,
    Vector const* sourcePosition, Vector const* targetPosition, void* hit, void* attack, int32_t statusEvent, uint64_t const* usedItem,
    FixedString const* statusId, uint8_t statusRemoveCause, void* unknown, uint8_t checkedAbility, uint8_t checkedSkill)
{
    InitContextData(context, source, sourceProxy, target, targetProxy, *sourcePosition, *targetPosition, hit, attack,
        statusEvent, usedItem, statusId, statusRemoveCause, unknown, checkedAbility, checkedSkill);
    return context;
}

// Part of its callers there: a number outside the list is no spell type.
uint8_t GetSpellType(int32_t type) { return type >= 1 && type <= 11 ? (uint8_t)type : 0; }

using SpellConditionsProc = void (void* conditions, void const* spell, int32_t kind, void const* textKey);
SpellConditionsProc* GetSpellConditions{ nullptr };

void* BuildSpellRoll(void* spell, void* roll, uint8_t kind, void* textKey)
{
    GetSpellConditions(roll, spell, kind, textKey);
    return roll;
}

using TargetValidationProc = void (void* result, void* view, void* spell, uint64_t const* caster, OptionalHandle cast, OptionalVector source,
    void const* target, void* classDescriptions, void* levelMapValues, void* levelManager, void* machine, void* statusPrototypes,
    void* itemWall, void* stats, void* factions, void* globalSwitches);
TargetValidationProc* GetSpellTargetValidation{ nullptr };

void* ValidateSpellTarget(void* result, void* view, void* spell, uint64_t const* caster, OptionalHandle const* cast, OptionalVector const* source,
    void const* target, void* classDescriptions, void* levelMapValues, void* levelManager, void* machine, void* statusPrototypes,
    void* itemWall, void* stats, void* factions, void* globalSwitches)
{
    GetSpellTargetValidation(result, view, spell, caster, *cast, *source, target, classDescriptions, levelMapValues, levelManager,
        machine, statusPrototypes, itemWall, stats, factions, globalSwitches);
    return result;
}

using SeeAtPositionProc = bool (void* observer, void const* observerPosition, void* target, void const* targetPosition, void* raycaster,
    void* grid, bool altRange, bool thirdRay, SightFlags flags, bool skipRange, bool useBaseSight);
SeeAtPositionProc* CanSeeEntityAtPosition{ nullptr };

bool HasLineOfSight(void* observer, void const* observerPosition, void* target, void const* targetPosition, void* raycaster,
    void* grid, bool altRange, bool thirdRay, uint16_t flags, bool skipRange, bool useBaseSight)
{
    return CanSeeEntityAtPosition(observer, observerPosition, target, targetPosition, raycaster, grid, altRange, thirdRay,
        SightFlags{ flags }, skipRange, useBaseSight);
}

// Only the view's world is used, and small values behind references travel by value there.
using EntityLevelProc = void* (void* world, uint64_t entity, void* levelManager);
EntityLevelProc* GetEntityLevel{ nullptr };

void* GetLevelOfEntity(void** view, uint64_t const* entity, void* levelManager) { return GetEntityLevel(view[0], *entity, levelManager); }

// Where the pad's target cycle aims at an entity: the middle of its body. Part of ecl::PickingHelper::SelectObject there, which
// asks this of characters and items and takes the place of everything else.
using BoundComponentProc = void const* (void* world, uint64_t entity);
using BoundCenterProc = Vector (void const* bound, int32_t type, OptionalVector const* position);
BoundComponentProc* GetBoundComponent{ nullptr };
BoundCenterProc* GetBoundCenter{ nullptr };
struct WorldEntity { uint64_t Entity; void* World; };

Vector* AimPoint(Vector* out, WorldEntity const* entity)
{
    OptionalVector none{};
    auto bound = GetBoundComponent(entity->World, entity->Entity);
    *out = bound ? GetBoundCenter(bound, 2, &none) : Vector{ FLT_MAX, FLT_MAX, FLT_MAX };
    return out;
}

void BindTargetChecks(StaticSymbols& symbols)
{
    if (GetBoundComponent && GetBoundCenter) symbols.ecl__PickingHelper__GetAimPoint = (void*)&AimPoint;
    if (InitContextData) symbols.eoc__ConditionContext__Init = (void*)&InitConditionContext;
    symbols.eoc__SpellPrototype__GetSpellType = (void*)&GetSpellType;
    if (GetSpellConditions) symbols.eoc__SpellRoll__Build = (void*)&BuildSpellRoll;
    if (GetSpellTargetValidation) symbols.ecl__ValidateSpellTarget = (void*)&ValidateSpellTarget;
    // A table starts with the distance to the whole object and the type's description.
    if (auto table = static_cast<uint8_t*>(Symbol("__ZTVN3eoc10spell_cast10BaseTargetE"))) symbols.eoc__spell_cast__BaseTarget__VMT = table + 16;
    if (GetEntityLevel) symbols.ecl__GetEntityLevel = (void*)&GetLevelOfEntity;
    if (CanSeeEntityAtPosition) symbols.eoc__HasLineOfSight = (void*)&HasLineOfSight;
}
