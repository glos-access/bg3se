#include <Extender/Client/NavigationInput.h>
#include <Extender/Client/PadInput.h>
#include <Extender/Client/NavigationAudio.h>
#include <Extender/Client/WorldAction.h>
#include <GameDefinitions/Controllers/Input.h>
#include <GameDefinitions/Input.h>
#include <GameDefinitions/Picking.h>
#include <GameDefinitions/Level.h>
#include <GameDefinitions/Ai.h>

/// <lua_module>Navigation</lua_module>
BEGIN_NS(ecl::lua::navigation)
bool CanOwnInput() { return bg3se::navigation::GetInput().Available(); }
bool SetInputContext(lua_State* L,STDString context,Array<int> chords) {
    graph::RequireUpdate(L);
    bg3se::navigation::Input::Bindings bindings{};
    for(auto chord:chords) if(chord>=0&&chord<4096) bindings[chord]=true;
    return bg3se::navigation::GetInput().Publish(std::string(context.c_str()),bindings);
}
void ResetInput() { bg3se::navigation::GetInput().Reset(); }
UserReturn PollInput(lua_State* L) {
    graph::RequireUpdate(L); auto event=bg3se::navigation::GetInput().Poll();
    if(!event) { lua::push(L,nullptr); return 1; }
    lua::push(L,STDString(event->Context.c_str())); lua::push(L,event->Chord); lua::push(L,event->Repeat); return 3;
}
Array<int> GetHeldInput(lua_State* L) {
    graph::RequireUpdate(L); Array<int> result;
    for(auto chord:bg3se::navigation::GetInput().Held()) result.push_back(chord);
    return result;
}
void SetAudioActive(lua_State* L,bool active) {
    graph::RequireUpdate(L); bg3se::navigation::audio::Renew(active&&bg3se::navigation::GetInput().Focused());
}
bool PlayCue(lua_State* L,STDString bytes,float gain,float pan,float pitch) {
    graph::RequireUpdate(L); return bg3se::navigation::audio::Play(std::string_view(bytes.data(),bytes.size()),gain,pan,pitch);
}
bool SetTone(lua_State* L,int slot,float frequency,float gain,float pan) {
    graph::RequireUpdate(L); return bg3se::navigation::audio::Tone(slot,frequency,gain,pan);
}
bool SetLoopCue(lua_State* L,int slot,STDString bytes,float gain,float pan,float pitch) {
    graph::RequireUpdate(L); return bg3se::navigation::audio::Loop(slot,std::string_view(bytes.data(),bytes.size()),gain,pan,pitch);
}
void StopAudio() { bg3se::navigation::audio::Stop(); }
UserReturn GetAudioStatus(lua_State* L) {
    lua::push(L,bg3se::navigation::audio::Running()); lua::push(L,bg3se::navigation::audio::Error()); return 2;
}
// Return the game's walkable surface closest to a full 3D position. Height is
// retained by the caller; there is no highest-floor or horizontal-only fallback.
UserReturn SampleSurface(lua_State* L,glm::vec3 position) {
    graph::RequireUpdate(L); auto grid=lua::level::GetAiGrid(L);
    AiSubgrid* subgrid{}; AiTilePos tilePos{}; AiGridTile const* tile{};
    if(!grid || !grid->ToTilePos(AiGrid::ToWorldPos(position),subgrid,tilePos,tile)
        || !tile) { lua::push(L,nullptr); lua::push(L,STDString("no navigation tile")); return 2; }
    if(tile->Flags.IsBlocker() || tile->Flags.IsObstacle()) {
        lua::push(L,nullptr); lua::push(L,STDString("blocked navigation tile"));
        lua::push(L,(uint64_t)tile->Flags.Flags); return 3;
    }
    position.y=subgrid->Translate.y+tile->GetLocalMaxHeight();
    lua::push(L,position);
    auto key=std::to_string(tilePos.SubgridId)+":"+std::to_string(tilePos.X)+":"+std::to_string(tilePos.Y);
    lua::push(L,STDString(key.c_str()));
    lua::push(L,tile->Flags.GetGroundSurface()); lua::push(L,tile->Flags.GetCloudSurface()); return 4;
}
// The AI grid tile at a full 3D position, as the wall radar reads it: its flags, its ground
// and cloud surfaces, its floor heights and its ground material (MaterialType, whose names are
// the states of the footstep events' Material_Type switch), in a table of its own. Ext.Level.GetTileDebugInfo
// fills one shared record and returns it unchanged when no tile is found, so a miss read as
// the tile asked before; here a miss is nil and why. A tile flagged WalkBlock or any other
// blocking flag is an answer, not a refusal; a Blocker tile is not, since ToTilePos skips it,
// so it comes back as "no navigation tile", as it has no height in GetHeightsAt either.
UserReturn SampleTile(lua_State* L,glm::vec3 position) {
    graph::RequireUpdate(L); auto grid=lua::level::GetAiGrid(L);
    AiSubgrid* subgrid{}; AiTilePos tilePos{}; AiGridTile const* tile{};
    if(!grid || !grid->ToTilePos(AiGrid::ToWorldPos(position),subgrid,tilePos,tile) || !tile || !subgrid) {
        lua::push(L,nullptr); lua::push(L,STDString("no navigation tile")); return 2;
    }
    lua_createtable(L,0,6);
    lua::setfield(L,"Flags",tile->Flags.GetFlags());
    lua::setfield(L,"Material",tile->Flags.GetMaterial());
    lua::setfield(L,"GroundSurface",tile->Flags.GetGroundSurface());
    lua::setfield(L,"CloudSurface",tile->Flags.GetCloudSurface());
    lua::setfield(L,"MinHeight",subgrid->Translate.y+tile->GetLocalMinHeight());
    lua::setfield(L,"MaxHeight",subgrid->Translate.y+tile->GetLocalMaxHeight());
    return 1;
}
// A copy that fails cleanly when the memory is not there. The shroud chain below uses offsets
// reversed from the executable, so every link is copied out this way before it is used. It asks
// nothing of Windows: VirtualQuery looks through every page of the region the address lies in,
// and in the game's heap, of several gigabytes, the seven questions of one shroud read held the
// client update for 64 ms on average (51 reads on 2026-12-26, WLD_Main_A).
static bool TryCopy(void const* from,void* to,size_t size) {
    if(!from) return false;
    __try { memcpy(to,from,size); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template<class T> static bool TryAt(void const* base,size_t offset,T& out) {
    return base && TryCopy((uint8_t const*)base+offset,&out,sizeof(T));
}
template<class T> static T ReadAt(void const* base,size_t offset) {
    T value{}; memcpy(&value,(uint8_t const*)base+offset,sizeof(T)); return value;
}
using ShroudMap=HashMap<int32_t,uint8_t*>;
// The grid under a key, nullptr without one; false when the map cannot be read.
static bool FindShroudGrid(ShroudMap* map,int32_t key,uint8_t*& grid) {
    __try { auto entry=map->try_get(key); grid=entry?*entry:nullptr; return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The first byte of every cell, stride bytes apart.
static bool TryCopyCells(uint8_t const* cells,char* to,size_t count,size_t stride) {
    if(stride==1) return TryCopy(cells,to,count);
    __try { for(size_t i=0;i<count;i++) to[i]=(char)cells[i*stride]; return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The client's explored-area grid (fog of war, "shroud"), as the minimap shows it.
// Reversed on bg3_dx11 v4.76.31.656 from the NETMSG_SHROUD_UPDATE handler:
// CurrentLevel+0xB8 -> +0x48 -> HashMap<int32,Grid*>* at +0x10, key -1. Grid: +0x0C
// float cells per AI tile, +0x10 cells, +0x18 byte size, +0x20/+0x24 width/height,
// +0x28..+0x34 min X/Z and max X/Z (int AI tiles of 0.5 m), +0x38 bytes per cell.
// Column is (2x-minX)*scale, row is (2z-minZ)*scale (server reveal FUN_1441f55a0
// takes floor(2x), floor(2z) via FUN_140e4fe00). 0 is shrouded, 255 explored.
UserReturn GetShroud(lua_State* L) {
    graph::RequireUpdate(L);
    auto manager=GetStaticSymbols().GetClientLevelManager();
    auto level=manager?manager->CurrentLevel:nullptr;
    auto fail=[L](char const* reason) { lua::push(L,nullptr); lua::push(L,STDString(reason)); return 2; };
    uint8_t* owner{}; uint8_t* data{}; ShroudMap* map{}; uint8_t* found{}; uint8_t grid[0x48];
    if(!level || !TryAt(level,0xB8,owner)) return fail("no client level");
    if(!TryAt(owner,0x48,data)) return fail("no shroud owner");
    if(!TryAt(data,0x10,map)) return fail("no shroud data");
    if(!map || !FindShroudGrid(map,-1,found)) return fail("no shroud map");
    if(!TryCopy(found,grid,sizeof(grid))) return fail("no shroud grid");
    auto scale=ReadAt<float>(grid,0x0C); auto cells=ReadAt<uint8_t*>(grid,0x10);
    auto size=ReadAt<uint64_t>(grid,0x18);
    auto width=ReadAt<int32_t>(grid,0x20), height=ReadAt<int32_t>(grid,0x24);
    auto stride=ReadAt<int32_t>(grid,0x38);
    if(!(scale>0) || width<=0 || height<=0 || stride<=0 || stride>16
        || size!=(uint64_t)width*height*stride || size>(64ull<<20))
        return fail("unexpected shroud layout");
    STDString packed; packed.resize((size_t)width*height);
    if(!TryCopyCells(cells,packed.data(),packed.size(),stride)) return fail("shroud cells not readable");
    lua_createtable(L,0,9);
    lua::setfield(L,"Scale",scale);
    lua::setfield(L,"MinX",ReadAt<int32_t>(grid,0x28)); lua::setfield(L,"MinZ",ReadAt<int32_t>(grid,0x2C));
    lua::setfield(L,"MaxX",ReadAt<int32_t>(grid,0x30)); lua::setfield(L,"MaxZ",ReadAt<int32_t>(grid,0x34));
    lua::setfield(L,"Width",width); lua::setfield(L,"Height",height);
    lua_pushlstring(L,packed.data(),packed.size()); lua_setfield(L,-2,"Cells");
    return 1;
}
// The AI subgrid at a position: its world translation and, on moving platforms such
// as the Nautiloid, the platform-relative position the subgrid was authored at.
UserReturn GetSubgridInfo(lua_State* L,glm::vec3 position) {
    graph::RequireUpdate(L); auto grid=lua::level::GetAiGrid(L);
    AiSubgrid* subgrid{}; AiTilePos tilePos{}; AiGridTile const* tile{};
    if(!grid || !grid->ToTilePos(AiGrid::ToWorldPos(position),subgrid,tilePos,tile) || !subgrid) {
        lua::push(L,nullptr); return 1;
    }
    lua_createtable(L,0,6);
    lua::setfield(L,"Translate",subgrid->Translate);
    lua::setfield(L,"RelativePlatformPosition",subgrid->RelativePlatformPosition);
    lua::setfield(L,"CellSize",subgrid->CellSize);
    lua::setfield(L,"SizeX",subgrid->SizeX); lua::setfield(L,"SizeY",subgrid->SizeY);
    lua::setfield(L,"IsActive",subgrid->IsActive);
    return 1;
}
Array<SurfaceTemplate*> GetSurfaceTemplates(lua_State* L) {
    graph::RequireUpdate(L); Array<SurfaceTemplate*> result;
    auto bank=GetStaticSymbols().GetGlobalTemplateBank();
    if(bank) for(auto const& entry:bank->Templates) {
        auto tmpl=entry.Value;
        if(tmpl && tmpl->GetTemplateType()==GFS.strsurface) result.push_back(static_cast<SurfaceTemplate*>(tmpl));
    }
    return result;
}
// The pointer hover for a point and, unless it is ground alone, the target there
// (WorldAction.h: PlaceHover, AimHover). Writes nothing when it refuses.
static char const* BuildHover(lua_State* L,PlayerPickingHelper* picking,glm::vec3 point,std::optional<EntityHandle> target) {
    namespace action=bg3se::navigation::action;
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    if(!std::isfinite(point.x)||!std::isfinite(point.y)||!std::isfinite(point.z)) return "invalid position";
    if(target && !helpers->GetRawComponent(*target,ExtComponentType::Transform)) return "target has no transform";
    // Preserve game-owned picking validity metadata. Clear the former hit
    // identities, then replace the positions and target.
    action::PlaceHover(picking->Inner,point);
    auto grid=lua::level::GetAiGrid(L); AiSubgrid* subgrid{}; AiTilePos tilePos{}; AiGridTile const* tile{};
    if(grid && grid->ToTilePos(AiGrid::ToWorldPos(point),subgrid,tilePos,tile) && tile) {
        picking->Inner.AiGridTile=tile->Flags.Flags;
        // MoveTo's target preparer checks the native valid-ground bit before
        // using Position. Derive it from this target's navigation tile, rather
        // than inheriting whether the physical pointer happened to hit ground.
        if(!tile->Flags.IsBlocker() && !tile->Flags.IsObstacle()) picking->Inner.field_154_Flags|=1;
        else picking->Inner.field_154_Flags&=~1;
    }
    picking->TargetOverride=point;
    if(target) action::AimHover(picking->Inner,*target,point,action::ClassifyHit(
        helpers->GetComponent<ecl::Character>(*target)!=nullptr,
        helpers->GetRawComponent(*target,ExtComponentType::Death)!=nullptr));
    return nullptr;
}
// Shared by the spell checks below (GetHitChance, ValidateFrom, ProjectilePathFrom, SightAt).
struct NeededSymbol { void const* Symbol; char const* Name; };
// The name of the first symbol a check needs that the mappings left null, or nullptr.
static char const* MissingSymbol(std::initializer_list<NeededSymbol> needed) {
    for(auto const& need:needed) if(!need.Symbol) return need.Name;
    return nullptr;
}
// The game's prototype of a spell, from its SpellPrototypeManager, or nullptr.
static bg3se::stats::SpellPrototype* FindSpellPrototype(FixedString const& spellId) {
    auto manager=*GetStaticSymbols().eoc__SpellPrototypeManager;
    auto found=manager?manager->Spells.try_get(spellId):nullptr;
    return found?*found:nullptr;
}
static_assert(offsetof(bg3se::stats::SpellPrototype,SpellTypeId)==4,"the spell type GetSpellType is given (+4)");
static bool IsFinite(glm::vec3 const& p) { return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z); }
// The game's "no position" answer, FLT_MAX in each coordinate, tested as the game tests it.
static bool IsNoPosition(glm::vec3 const& p) {
    auto unset=[](float c) { return std::abs(c-FLT_MAX)<FLT_EPSILON; };
    return unset(p.x)&&unset(p.y)&&unset(p.z);
}
// The given position, else the entity's own (its TransformComponent). Returns the reason when
// there is none, or invalid when it is not finite.
static char const* PositionOrOwn(lua_State* L,EntityHandle entity,std::optional<glm::vec3> const& given,char const* invalid,glm::vec3& out) {
    if(given) out=*given;
    else {
        auto transform=State::FromLua(L)->GetEntitySystemHelpers().GetComponent<bg3se::TransformComponent>(entity);
        if(!transform) return "caster has no transform";
        out=transform->Transform.Translate;
    }
    return IsFinite(out)?nullptr:invalid;
}
// The optional arguments of the game's spell checks, and eoc::spell_cast::BaseTarget as they
// pass it (copied field by field, never called through its vtable).
struct OptionalEntity { uint64_t Handle; bool Has; };
struct OptionalPosition { glm::vec3 Position; bool Has; };
struct GameTarget { void* VMT; uint64_t Target; OptionalEntity Proxy; OptionalPosition Position; };
static_assert(offsetof(OptionalPosition,Has)==0x0C && offsetof(OptionalEntity,Has)==0x08,"optional layouts");
static_assert(offsetof(GameTarget,Target)==0x08 && offsetof(GameTarget,Proxy)==0x10
    && offsetof(GameTarget,Position)==0x20 && sizeof(GameTarget)==0x30,"BaseTarget layout");
// A BaseTarget for the Lua value at index: an entity handle, or a vec3 ground position. Returns
// the reason when it is neither, not live, or not finite.
static char const* ParseTarget(lua_State* L,int index,GameTarget& out) {
    uint64_t const none=EntityHandle{}.Handle;
    out=GameTarget{GetStaticSymbols().eoc__spell_cast__BaseTarget__VMT,none,{none,false},{{},false}};
    auto type=lua_type(L,index);
    if(type==LUA_TTABLE) {
        out.Position={bg3se::lua::get<glm::vec3>(L,index),true};
        return IsFinite(out.Position.Position)?nullptr:"invalid target position";
    }
    if(type!=LUA_TLIGHTCPPOBJECT) return "target must be an entity or a position";
    auto handle=bg3se::lua::get<EntityHandle>(L,index);
    if(!State::FromLua(L)->GetEntitySystemHelpers().GetEntityWorld()->IsValid(handle)) return "target is not a live entity";
    out.Target=handle.Handle;
    return nullptr;
}
// The world view the game's systems pass to these checks: the world twice, then its entity
// storage, its query registry and its group allocator.
static std::array<void*,5> WorldView(ecs::EntityWorld* world) {
    return {world,world,world->Storage,&world->Queries,&world->GroupAllocator};
}
static_assert(offsetof(ecs::EntityWorld,Queries)==0x198 && offsetof(ecs::EntityWorld,Storage)==0x210
    && offsetof(ecs::EntityWorld,GroupAllocator)==0x308,"EntityWorld members where the world view takes them");
// The part of the EoC client that the roll evaluation and the target validator take as their
// client data (+0x1D0).
static void* ClientData(void* client) { return (uint8_t*)client+0x1D0; }
// An entity handle the game would look at: its type part (the top ten bits) in range, and not
// the null handle.
static bool IsUsableHandle(uint64_t handle) {
    constexpr unsigned TypeShift=54; constexpr uint64_t MaxType=0x40;
    return (handle>>TypeShift)<=MaxType && handle!=EntityHandle{}.Handle;
}
// Where the game aims at an entity: the point of the pad's target cycle, on its body, which
// WriteHover puts in the hover, and which the preview's flight then ends at. False when the game
// does not give it.
static bool AimPointOf(ecs::EntityWorld* world,uint64_t handle,glm::vec3& out) {
    auto getAim=GetStaticSymbols().ecl__PickingHelper__GetAimPoint;
    if(!getAim || !world || !IsUsableHandle(handle) || !world->IsValid(EntityHandle{handle})) return false;
    // The entity with its world, as the cycle passes it.
    struct WorldEntity { uint64_t Entity; void* World; } entity{handle,world};
    using AimPointProc=glm::vec3* (glm::vec3* out,WorldEntity const* entity);
    glm::vec3 point{};
    ((AimPointProc*)getAim)(&point,&entity);
    if(!IsFinite(point) || IsNoPosition(point)) return false;
    out=point; return true;
}
// The caster's live cast (IsCastingComponent) and its state, when that cast is of spellId; else
// nullptr, as a cast of another spell is not this one's.
static bg3se::ecl::spell_cast::StateComponent* CastOfSpell(lua_State* L,EntityHandle caster,FixedString const& spellId,EntityHandle* cast) {
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto casting=helpers->GetComponent<bg3se::spell_cast::IsCastingComponent>(caster);
    auto state=casting?helpers->GetComponent<bg3se::ecl::spell_cast::StateComponent>(casting->Cast):nullptr;
    if(!state || !(state->Spell.Prototype==spellId)) return nullptr;
    if(cast) *cast=casting->Cast;
    return state;
}
// The game's hit chance for a spell from caster on target, computed as the client's task info
// (FUN_141fbabd0, the builder of UIData.ActiveTask and HitChanceDesc) computes it, but from
// sourcePosition when given. The task info passes the planned cast spot or the caster's own
// position as the Thoth condition context's SourcePosition; this passes the caller's, or the
// caster's position. The call sequence is the task info's (ecl::TaskInfo::HitChance in
// BinaryMappings.xml): HitDesc, AttackDesc (with the target's HealthComponent), the condition
// context, the hit's SpellId, the roll expression (mode 2 for Teleportation spells, else 1),
// then the evaluation with the caster's spell ModificationContainerComponent. The Guid the
// task info sets at +0x70/+0x168 after building the context, its spell task's SpellCastGuid,
// is taken from the caster's live cast when that is this spell. Left at the context's own
// default: the byte at +0x80/+0x178 (from FUN_140fd7ae0 over the caster's weapons). The
// target's proxy is not looked up.
// Returns a table {Probability, Total, Base, Advantage, Disadvantage, AdvantageCount,
// DisadvantageCount, ModifierCount}, where Total and Base are the percentages the hit chance
// panel shows, or nil and the reason: "missing symbol <name>", "no client", "no world",
// "caster is not a live entity", "target is not a live entity", "no spell <name>",
// "caster has no transform", "invalid source position", "target has no position",
// "not a hit roll" (a negative probability, which the panel does not show).
UserReturn GetHitChance(lua_State* L,EntityHandle caster,FixedString spellId,EntityHandle target,std::optional<glm::vec3> sourcePosition) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({
        {sym.eoc__HitDesc__Init,"eoc::HitDesc::Init"},{sym.eoc__HitDesc__Destroy,"eoc::HitDesc::Destroy"},
        {sym.eoc__AttackDesc__Init,"eoc::AttackDesc::Init"},
        {sym.eoc__ConditionContext__Init,"eoc::ConditionContext::Init"},
        {sym.eoc__ConditionContext__Destroy,"eoc::ConditionContext::Destroy"},
        {sym.eoc__gConditionStatusId,"eoc::gConditionStatusId"},
        {sym.gRPGStats,"gRPGStats"},
        {sym.eoc__gSpellRollSource,"eoc::gSpellRollSource"},
        {sym.eoc__SpellPrototype__GetSpellType,"eoc::SpellPrototype::GetSpellType"},
        {sym.eoc__SpellRoll__Build,"eoc::SpellRoll::Build"},{sym.eoc__SpellRoll__HitChance,"eoc::SpellRoll::HitChance"},
        {sym.eoc__SpellPrototypeManager,"eoc::SpellPrototypeManager"}})) return fail(STDString("missing symbol ")+missing);
    auto client=sym.GetEoCClient();
    if(!client) return fail("no client");
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    if(!world->IsValid(caster)) return fail("caster is not a live entity");
    if(!world->IsValid(target)) return fail("target is not a live entity");
    auto proto=FindSpellPrototype(spellId);
    if(!proto) return fail(STDString("no spell ")+spellId.GetString());

    glm::vec3 source;
    if(auto reason=PositionOrOwn(L,caster,sourcePosition,"invalid source position",source)) return fail(reason);
    // As FUN_140f1b8e0 does for the task info's target with no spell type.
    bg3se::spell_cast::BaseTarget aim; aim.Target=target;
    glm::vec3 targetPosition=aim.DoGetTargetPosition(world,SpellType::None,nullptr);
    if(IsNoPosition(targetPosition)) return fail("target has no position");

    using HitInitProc=void* (void* hit);
    using HitDestroyProc=void (void* hit);
    using AttackInitProc=void* (void* attack,void* hit,bg3se::HealthComponent* health);
    using ContextInitProc=void* (void* context,uint64_t source,uint64_t sourceProxy,uint64_t target,uint64_t targetProxy,
        glm::vec3 const* sourcePosition,glm::vec3 const* targetPosition,void* hit,void* attack,int32_t statusEvent,
        uint64_t const* usedItem,FixedString const* statusId,uint8_t statusRemoveCause,void* unknown,uint8_t checkedAbility,
        uint8_t checkedSkill);
    using ContextDestroyProc=void (void* context);
    using SpellTypeProc=uint8_t (int32_t type);
    using RollBuildProc=void* (bg3se::stats::SpellPrototype* spell,void* roll,uint8_t mode,void* source);
    using HitChanceProc=float (void* roll,void* context,FixedString const* spellId,void* modifications,void* evaluator,void* clientData);
    // Sizes from the game's own stack frame: HitDesc 0x1B0, AttackDesc 0x20, context 0x190, roll 0x18.
    alignas(16) uint8_t hit[0x200]{}; alignas(16) uint8_t attack[0x40]{};
    alignas(16) uint8_t context[0x200]{}; alignas(16) uint8_t roll[0x40]{};
    uint64_t const none=EntityHandle{}.Handle;

    ((HitInitProc*)sym.eoc__HitDesc__Init)(hit);
    ((AttackInitProc*)sym.eoc__AttackDesc__Init)(attack,hit,helpers->GetComponent<bg3se::HealthComponent>(target));
    ((ContextInitProc*)sym.eoc__ConditionContext__Init)(context,caster.Handle,none,target.Handle,none,&source,&targetPosition,
        hit,attack,0,&none,sym.eoc__gConditionStatusId,3,nullptr,0,0x13);
    // The spell cast the roll belongs to, as the task info copies its own (the spell task's
    // SpellCastGuid, ecl::CharacterTask_Spell +0x550) to +0x70 and +0x168 right after building
    // the context: from it the roll knows whose spell it is, and so the spellcasting ability.
    // Taken from the caster's live cast when it is this spell (the cast being aimed:
    // ecl::spell_cast::StateComponent); else left empty.
    if(auto castState=CastOfSpell(L,caster,spellId,nullptr)) {
        *reinterpret_cast<Guid*>(context+0x70)=castState->SpellCastGuid;
        *reinterpret_cast<Guid*>(context+0x168)=castState->SpellCastGuid;
    }
    // context.HitDescription->SpellId, as the task info sets it (FixedString assignment).
    *reinterpret_cast<FixedString*>(hit+0x150)=proto->SpellId;
    auto modifications=helpers->GetComponent<bg3se::spell::SpellModificationContainerComponent>(caster);
    auto spellType=((SpellTypeProc*)sym.eoc__SpellPrototype__GetSpellType)((int32_t)proto->SpellTypeId);
    uint8_t mode=spellType==(uint8_t)SpellType::Teleportation?2:1;
    ((RollBuildProc*)sym.eoc__SpellRoll__Build)(proto,roll,mode,*sym.eoc__gSpellRollSource);
    float probability=((HitChanceProc*)sym.eoc__SpellRoll__HitChance)(roll,context,&proto->SpellId,modifications,
        *sym.gRPGStats,ClientData(client));
    bool advantage=context[0xA8]!=0, disadvantage=context[0xA9]!=0;
    auto advantages=*reinterpret_cast<int32_t const*>(context+0x94);
    auto disadvantages=*reinterpret_cast<int32_t const*>(context+0xA4);
    auto modifiers=*reinterpret_cast<int32_t const*>(context+0xBC);

    // The task info's cleanup (ecl::TaskInfo::HitChanceCleanup), then the roll's array. The
    // Array::Clear it runs on both arrays first (FUN_1405bc6c0) destroys no elements, it only
    // swaps the buffer for an empty one, so freeing the buffer is the same.
    ((ContextDestroyProc*)sym.eoc__ConditionContext__Destroy)(context);
    if(auto buffer=*reinterpret_cast<void**>(attack+0x10)) GameFree(buffer);
    ((HitDestroyProc*)sym.eoc__HitDesc__Destroy)(hit);
    if(auto buffer=*reinterpret_cast<void**>(roll+0x08)) GameFree(buffer);

    if(!(probability>=0.0f)) return fail("not a hit roll");
    // The panel's rounding: Total from the probability, Base with the advantage taken out.
    int total=probability<=0.0f?(int)std::round(probability*100.0f)
        :probability<=0.01f?1:(probability>=0.99f&&probability<1.0f)?99:(int)std::round(probability*100.0f);
    float base=probability;
    if(advantage&&!disadvantage) base=1.0f-std::sqrt(1.0f-probability);
    else if(disadvantage&&!advantage) base=std::sqrt(probability);
    lua_createtable(L,0,8);
    lua::setfield(L,"Probability",probability);
    lua::setfield(L,"Total",total); lua::setfield(L,"Base",(int)std::round(base*100.0f));
    lua::setfield(L,"Advantage",advantage); lua::setfield(L,"Disadvantage",disadvantage);
    lua::setfield(L,"AdvantageCount",advantages); lua::setfield(L,"DisadvantageCount",disadvantages);
    lua::setfield(L,"ModifierCount",modifiers);
    return 1;
}
// The client's target validation of a spell (FUN_141f734e0, what the task info and the
// projectile preview ask before they show "Target is out of sight!" and the like), from
// sourcePosition when given, else from the caster's position. target is an entity handle or
// a vec3 ground position. The arguments are those the game's own callers build from globals
// (the projectile preview FUN_141f6be00, and FUN_144247760, which builds them all itself):
// the client world view, the caster's SpellBook SpellId with its prototype, the caster's
// handle, the caster's spell cast entity when IsCasting names a cast of this spell (else none, a case the
// validator checks for), the position, a BaseTarget, then four GuidResourceManager singletons
// and the level manager, the client's +0x1D0, the status prototypes, RPGStats and the global
// switches. The result is released with the game's own destructor.
// Returns a table {Code, Valid, SubResultCount, ExtraCount, CastEntity}: Code is the game's
// targeting result (1 valid; the others are the codes of the message table FUN_141b46190),
// CastEntity whether a spell cast entity was passed. Or nil and the reason: "missing symbol
// <name>", "no client", "no world", "caster is not a live entity", "target is not a live
// entity", "target must be an entity or a position", "invalid target position", "no spell
// book", "spell not in caster's spell book", "no spell <name>", "no GuidResourceManager",
// "no ClassDescriptions", "no LevelMapValues", "no itemwall TemplatesManager",
// "no FactionContainer", "caster has no transform", "invalid source position".
UserReturn ValidateFrom(lua_State* L,EntityHandle caster,FixedString spellId,bg3se::lua::AnyRef target,std::optional<glm::vec3> sourcePosition) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({
        {sym.ecl__ValidateSpellTarget,"ecl::ValidateSpellTarget"},
        {sym.ecl__SpellTargetValidation__Destroy,"ecl::SpellTargetValidation::Destroy"},
        {sym.eoc__spell_cast__BaseTarget__VMT,"eoc::spell_cast::BaseTarget::VMT"},
        {sym.eoc__GuidResources__GetClassDescriptions,"eoc::GuidResources::GetClassDescriptions"},
        {sym.eoc__GuidResources__GetLevelMapValues,"eoc::GuidResources::GetLevelMapValues"},
        {sym.eoc__GuidResources__GetItemWallTemplates,"eoc::GuidResources::GetItemWallTemplates"},
        {sym.eoc__GuidResources__GetFactionContainer,"eoc::GuidResources::GetFactionContainer"},
        {sym.eoc__gGuidResourceManager,"eoc::gGuidResourceManager"},{sym.ecl__LevelManager,"ecl::LevelManager"},
        {sym.eoc__StatusPrototypeManager,"eoc::StatusPrototypeManager"},{sym.gRPGStats,"gRPGStats"},
        {sym.ls__GlobalSwitches,"ls::GlobalSwitches"},{sym.eoc__SpellPrototypeManager,"eoc::SpellPrototypeManager"}}))
        return fail(STDString("missing symbol ")+missing);
    auto client=sym.GetEoCClient();
    if(!client) return fail("no client");
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    if(!world->IsValid(caster)) return fail("caster is not a live entity");

    uint64_t const none=EntityHandle{}.Handle;
    GameTarget aim;
    if(auto reason=ParseTarget(L,target.Index,aim)) return fail(reason);

    auto book=helpers->GetComponent<bg3se::spell::BookComponent>(caster);
    if(!book) return fail("no spell book");
    bg3se::SpellIdWithPrototype spell;
    bool inBook=false;
    for(auto const& entry:book->Spells) if(entry.Id.Prototype==spellId) { static_cast<bg3se::SpellId&>(spell)=entry.Id; inBook=true; break; }
    if(!inBook) return fail("spell not in caster's spell book");
    static_assert(offsetof(bg3se::SpellIdWithPrototype,SpellProto)==0x38 && offsetof(bg3se::SpellIdWithPrototype,SpellCastSource)==0x40,"SpellIdWithPrototype layout");
    spell.SpellProto=FindSpellPrototype(spell.Prototype);
    if(!spell.SpellProto) return fail(STDString("no spell ")+spell.Prototype.GetString());

    using SingletonProc=void* (void* resources);
    auto resources=*sym.eoc__gGuidResourceManager;
    if(!resources) return fail("no GuidResourceManager");
    auto classDescriptions=((SingletonProc*)sym.eoc__GuidResources__GetClassDescriptions)(resources);
    if(!classDescriptions) return fail("no ClassDescriptions");
    auto levelMapValues=((SingletonProc*)sym.eoc__GuidResources__GetLevelMapValues)(resources);
    if(!levelMapValues) return fail("no LevelMapValues");
    auto itemWall=((SingletonProc*)sym.eoc__GuidResources__GetItemWallTemplates)(resources);
    if(!itemWall) return fail("no itemwall TemplatesManager");
    auto factions=((SingletonProc*)sym.eoc__GuidResources__GetFactionContainer)(resources);
    if(!factions) return fail("no FactionContainer");

    OptionalPosition from{{},true};
    if(auto reason=PositionOrOwn(L,caster,sourcePosition,"invalid source position",from.Position)) return fail(reason);

    OptionalEntity cast{none,false};
    EntityHandle castEntity;
    if(CastOfSpell(L,caster,spell.Prototype,&castEntity) && world->IsValid(castEntity)) { cast.Handle=castEntity.Handle; cast.Has=true; }
    uint64_t casterHandle=caster.Handle;
    auto view=WorldView(world);

    using ValidateProc=void* (void* result,void* view,bg3se::SpellIdWithPrototype* spell,uint64_t const* caster,OptionalEntity const* cast,
        OptionalPosition const* source,GameTarget const* target,void* classDescriptions,void* levelMapValues,void* levelManager,
        void* clientData,void* statusPrototypes,void* itemWall,void* stats,void* factions,void* globalSwitches);
    using DestroyProc=void (void* result);
    // Result: code byte at +0, sub-results Array at +0x08 (size at +0x14), extra Array at +0x18 (size at +0x24).
    alignas(16) uint8_t result[0x40]{};
    ((ValidateProc*)sym.ecl__ValidateSpellTarget)(result,view.data(),&spell,&casterHandle,&cast,&from,&aim,classDescriptions,
        (uint8_t*)levelMapValues+0xA8,*sym.ecl__LevelManager,ClientData(client),*sym.eoc__StatusPrototypeManager,itemWall,
        *sym.gRPGStats,factions,*sym.ls__GlobalSwitches);
    auto code=result[0];
    auto subResults=*reinterpret_cast<int32_t const*>(result+0x14);
    auto extras=*reinterpret_cast<int32_t const*>(result+0x24);
    ((DestroyProc*)sym.ecl__SpellTargetValidation__Destroy)(result);

    lua_createtable(L,0,5);
    lua::setfield(L,"Code",(int)code); lua::setfield(L,"Valid",code==1);
    lua::setfield(L,"SubResultCount",subResults); lua::setfield(L,"ExtraCount",extras);
    lua::setfield(L,"CastEntity",cast.Has);
    return 1;
}
// The level an entity stands in, by the game's own lookup (FUN_141f6df70) in the spell preview
// system's level table (a LevelManager), as the projectile step does. The lookup divides by the
// bucket count of the table's Levels map (its first field, HashSize) and cannot be caught when it
// is zero, so an empty table is refused here.
// Returns the level, or nil and the reason: "no spell preview system", "level table is empty",
// or the caller's notFound.
static_assert(offsetof(bg3se::LevelManager,Levels)==0x98,"LevelManager.Levels where the level lookup reads it");
static_assert(offsetof(bg3se::EoCLevel,AiGrid)==0x80 && offsetof(bg3se::EoCLevel,CoverManager)==0x88,
    "EoCLevel members where the flight and sight checks take them");
static bg3se::EoCLevel* EntityLevel(lua_State* L,void** view,uint64_t const* handle,char const* notFound,char const** reason) {
    auto preview=State::FromLua(L)->GetEntitySystemHelpers().GetSystem<ecl::spell_preview::PreviewSystem>();
    if(!preview) { *reason="no spell preview system"; return nullptr; }
    auto buckets=(uint8_t const*)preview->LevelManager+offsetof(bg3se::LevelManager,Levels);
    uint32_t bucketCount{};
    if(!preview->LevelManager||!TryAt(buckets,0,bucketCount)||bucketCount==0) { *reason="level table is empty"; return nullptr; }
    using LevelProc=bg3se::EoCLevel* (void* view,uint64_t const* entity,void* levelManager);
    auto level=((LevelProc*)GetStaticSymbols().ecl__GetEntityLevel)(view,handle,preview->LevelManager);
    if(!level) *reason=notFound;
    return level;
}
// The game's own check of a projectile's flight, as the client's projectile preview makes it
// for the current target (FUN_141ee0b00 on bg3_dx11, the step that sets "Path is interrupted!"),
// but from a standing position of the caller's choice; without one, from the caster's position.
// The step's own calls are made in its order with the members of the preview system it passes:
// the caster's level and its physics scene object; the aimed position from a BaseTarget; the launch
// position from a planned cast spot (the step's TargetingComponent.field_154, here the given
// position, raised by 0.65 or 0.8 of the caster's height plus the spell's stat as the step
// does); the spell's trajectories and their projectile template (the template check that picks
// among several is called only when there are several); the aim adjusted for the 0.5 m
// tolerance; the segment query; then the arc, sampled by the game's trajectory object with the
// step's own per-step callback (the sweep, the pass-through re-run, the roof check); then the
// step's "interrupted" test, its target test and its blocker test. Nothing the step draws or
// spawns is done, and nothing is written to the game. Not reproduced: projectile chains (the
// preview's per-target entity list, which can override the trajectory of a later projectile);
// throw, jump and strike spells (only SpellType Projectile is accepted); templates without a
// collision path (trajectory kind 2). Liveness is the extender's IsValid and the target's
// presence its TransformComponent, where the step calls the game's own checks.
// target is an entity handle or a vec3 ground position. Returns a table {Interrupted,
// BlockedByRoof, ReachesTarget, Launch, Aim, End, Blocker, Hit, Template}: End is where the
// flight ends (the hit point, or the end of the arc), Blocker the entity the step counts as
// blocking (the entity the component reader lists in Blockers), Hit any entity the flight hit.
// Or nil and the reason: "missing symbol <name>", "no world", "no spell preview system",
// "caster is not a live entity", "target is not a live entity", "target must be an entity or a
// position", "invalid target position", "invalid position", "caster has no transform",
// "no spell <name>", "spell type <n> is not Projectile", "level table is empty", "caster has no level",
// "target has no position", "no trajectory for the spell", "no projectile template for the
// spell", "projectile template has no collision path".
UserReturn ProjectilePathFrom(lua_State* L,EntityHandle caster,FixedString spellId,bg3se::lua::AnyRef target,std::optional<glm::vec3> position) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({
        {sym.ecl__GetEntityLevel,"ecl::GetEntityLevel"},{sym.eoc__GetPhysicsScene,"eoc::GetPhysicsScene"},
        {sym.eoc__spell_cast__BaseTarget__VMT,"eoc::spell_cast::BaseTarget::VMT"},
        {sym.eoc__spell_cast__BaseTarget__GetTargetPosition,"eoc::spell_cast::BaseTarget::GetTargetPosition"},
        {sym.ecl__SpellPreview__GetLaunchPosition,"ecl::SpellPreview::GetLaunchPosition"},
        {sym.eoc__SpellPrototype__GetSpellType,"eoc::SpellPrototype::GetSpellType"},
        {sym.eoc__GetProjectileRadius,"eoc::GetProjectileRadius"},{sym.eoc__GetObjectSize,"eoc::GetObjectSize"},
        {sym.eoc__SpellPrototype__GetTrajectories,"eoc::SpellPrototype::GetTrajectories"},
        {sym.eoc__TemplateBank__GetProjectileTemplate,"eoc::TemplateBank::GetProjectileTemplate"},
        {sym.ecl__SpellPreview__CheckProjectileTemplate,"ecl::SpellPreview::CheckProjectileTemplate"},
        {sym.eoc__AdjustProjectileAim,"eoc::AdjustProjectileAim"},
        {sym.eoc__GuidResources__GetFactionContainer,"eoc::GuidResources::GetFactionContainer"},
        {sym.eoc__ProjectileQuery__GetSingleton,"eoc::ProjectileQuery::GetSingleton"},
        {sym.eoc__ProjectileTrajectory__InitDescription,"eoc::ProjectileTrajectory::InitDescription"},
        {sym.eoc__ProjectileTrajectory__VMT,"eoc::ProjectileTrajectory::VMT"},
        {sym.ecl__SpellPreview__OnProjectileStep,"ecl::SpellPreview::OnProjectileStep"},
        {sym.ecl__SpellPreview__ProjectileStepCopy,"ecl::SpellPreview::ProjectileStepCopy"},
        {sym.ecl__SpellPreview__ProjectileStepMoveOrFree,"ecl::SpellPreview::ProjectileStepMoveOrFree"},
        {sym.eoc__AiGrid__IsNearChasm,"eoc::AiGrid::IsNearChasm"},{sym.eoc__AiGrid__GetTileFlags,"eoc::AiGrid::GetTileFlags"},
        {sym.eoc__CanBlockProjectiles,"eoc::CanBlockProjectiles"},{sym.eoc__IsProjectileBlocker,"eoc::IsProjectileBlocker"},
        {sym.eoc__SpellPrototypeManager,"eoc::SpellPrototypeManager"}})) return fail(STDString("missing symbol ")+missing);
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    auto preview=helpers->GetSystem<ecl::spell_preview::PreviewSystem>();
    if(!preview) return fail("no spell preview system");
    if(!world->IsValid(caster)) return fail("caster is not a live entity");

    uint64_t const none=EntityHandle{}.Handle;
    auto live=[&](uint64_t handle) { return IsUsableHandle(handle) && world->IsValid(EntityHandle{handle}); };

    GameTarget aimTarget;
    if(auto reason=ParseTarget(L,target.Index,aimTarget)) return fail(reason);
    glm::vec3 standing;
    if(auto reason=PositionOrOwn(L,caster,position,"invalid position",standing)) return fail(reason);

    auto proto=FindSpellPrototype(spellId);
    if(!proto) return fail(STDString("no spell ")+spellId.GetString());
    using SpellTypeProc=uint8_t (int32_t type);
    uint8_t spellType=((SpellTypeProc*)sym.eoc__SpellPrototype__GetSpellType)((int32_t)proto->SpellTypeId);
    if(spellType!=(uint8_t)SpellType::Projectile) return fail(STDString("spell type ")+std::to_string(spellType).c_str()+" is not Projectile");
    bool jump=((uint64_t)proto->SpellFlags&(uint64_t)bg3se::SpellFlags::IsJump)!=0;

    auto view=WorldView(world);
    uint64_t casterHandle=caster.Handle;

    using PhysicsProc=void* (void* world,uint64_t caster);
    char const* noLevel=nullptr;
    auto level=EntityLevel(L,view.data(),&casterHandle,"caster has no level",&noLevel);
    if(!level) return fail(noLevel);
    void* aiGrid=level->AiGrid;
    // The extender's header calls it CoverManager; the flight check sweeps the arc through it.
    void* sweepGrid=level->CoverManager;
    // A plain lookup of the caster's entry in the world's storage; it takes no lock. The
    // sampler counts its own use of the object (+0x7A) around the arc and gives it back.
    void* physics=((PhysicsProc*)sym.eoc__GetPhysicsScene)(world,casterHandle);

    // The aim on an entity as the game takes it for a projectile: with the spell type, the lookup
    // (FUN_140f1b6d0) reads the target's physics body for types 3 and 11, not its feet. The step
    // itself passes no type, as its target already carries the point the targeting stored.
    using AimProc=glm::vec3* (glm::vec3* out,void* world,GameTarget const* target,uint8_t spellType,glm::vec3 const* fallback);
    glm::vec3 aim;
    ((AimProc*)sym.eoc__spell_cast__BaseTarget__GetTargetPosition)(&aim,world,&aimTarget,spellType,nullptr);
    // The preview flies to the point its hover holds. That is the aim point of the target cycle
    // (WriteHover), up to 0.6 m from what the lookup above gives: past an edge or under a beam
    // one flight was free and the other blocked (2026-12-27).
    AimPointOf(world,aimTarget.Target,aim);
    if(IsNoPosition(aim)) return fail("target has no position");
    // The target the step checks the flight against: the target itself, as no proxy is set here.
    uint64_t targetHandle=aimTarget.Target;

    // The preview's entry, which the step and its callback work in; the step starts it with
    // field_9 set and the verdicts clear. Its sets and arrays stay empty: the callback writes only
    // the positions.
    ecl::spell_preview::ProjectilePathEntry entry{};
    entry.field_9=true;
    // The launch from a planned spot: an ecl::spell_cast::TargetingComponent with only field_154
    // set, and the cast state's caster.
    using SpellCastTargeting=ecl::spell_cast::TargetingComponent;
    static_assert(offsetof(SpellCastTargeting,field_154)==0x154,"TargetingComponent.field_154 where the launch reads it");
    alignas(16) uint8_t targeting[sizeof(SpellCastTargeting)]{};
    new(targeting+offsetof(SpellCastTargeting,field_154)) std::optional<glm::vec3>(standing);
    uint64_t row[7]={(uint64_t)targeting,0,(uint64_t)&casterHandle,0,0,casterHandle,0};
    using LaunchProc=void* (void* out,void* view,uint64_t const* row,bg3se::stats::SpellPrototype* spell,uint8_t const* spellType,glm::vec3 const* aim);
    // The game hands this call a 0x30-byte slot of its own frame; room for more costs nothing.
    alignas(16) uint8_t launchOut[0x40]{};
    ((LaunchProc*)sym.ecl__SpellPreview__GetLaunchPosition)(launchOut,view.data(),row,proto,&spellType,&aim);
    entry.LaunchPosition=*reinterpret_cast<glm::vec3 const*>(launchOut);
    entry.LaunchBasePosition=*reinterpret_cast<glm::vec3 const*>(launchOut+sizeof(glm::vec3));
    entry.AimPosition=aim;
    auto& launch=entry.LaunchPosition;

    float radius=0.0f; uint8_t size=0;
    if(jump) {
        using RadiusProc=float (void* view,uint64_t const* entity);
        using SizeProc=uint8_t (void* view,uint64_t const* entity);
        radius=((RadiusProc*)sym.eoc__GetProjectileRadius)(view.data(),&casterHandle);
        size=((SizeProc*)sym.eoc__GetObjectSize)(view.data(),&casterHandle);
    }

    // The spell's trajectory names for the first target and the first projectile, then the template.
    using TrajectoriesProc=void* (bg3se::stats::SpellPrototype* spell,Array<FixedString>* out,int32_t targetIndex,int32_t targetCount,
        int32_t projectileIndex,glm::vec3 const* launchBase,glm::vec3 const* aim,void* rules);
    using TemplateProc=uint8_t* (void* bank,FixedString const* name);
    using CheckProc=bool (void* view,void* level,void* source,void* context,uint64_t const* caster,glm::vec3 const* launch,
        glm::vec3 const* aim,uint64_t* target,uint64_t* target2,bg3se::stats::SpellPrototype* spell,uint8_t* projectileTemplate,
        void* unused,float radius,uint8_t size,OptionalPosition const* launchHint);
    Array<FixedString> names;
    ((TrajectoriesProc*)sym.eoc__SpellPrototype__GetTrajectories)(proto,&names,0,1,0,
        &entry.LaunchBasePosition,&entry.AimPosition,preview->TrajectoryRules);
    if(names.empty()) return fail("no trajectory for the spell");
    uint8_t* projectileTemplate=nullptr;
    FixedString templateName;
    uint64_t target2=none;
    struct Candidate { FixedString Name; uint8_t* Template; };
    Array<Candidate> candidates;
    for(auto const& name:names)
        if(auto found=((TemplateProc*)sym.eoc__TemplateBank__GetProjectileTemplate)(preview->TemplateBank,&name)) candidates.push_back({name,found});
    for(auto const& candidate:candidates) {
        projectileTemplate=candidate.Template; templateName=candidate.Name;
        if(candidates.size()<2) break;
        OptionalPosition hint{launch,false};
        if(((CheckProc*)sym.ecl__SpellPreview__CheckProjectileTemplate)(view.data(),level,preview->ProjectileQuerySource,
            preview->ProjectileQueryContext,&casterHandle,&launch,&aim,&targetHandle,&target2,proto,candidate.Template,nullptr,
            radius,size,&hint)) break;
    }
    if(!projectileTemplate) return fail("no projectile template for the spell");
    if(projectileTemplate[0x172]==2) return fail("projectile template has no collision path");

    using AdjustProc=glm::vec3* (glm::vec3* out,void* grid,glm::vec3 const* launch,glm::vec3 const* aim,float tolerance,float* radius);
    glm::vec3 adjustedAim; float tolerance=0.5f;
    ((AdjustProc*)sym.eoc__AdjustProjectileAim)(&adjustedAim,aiGrid,&launch,&aim,0.5f,&tolerance);

    // The segment query the step's callback sweeps each step with.
    struct SegmentQuery {
        void* Grid; void* Source; void* Singleton; void* Context;
        glm::vec3 From; glm::vec3 To;
        uint64_t Caster; uint64_t Target; uint64_t Target2;
        uint8_t Flags; uint8_t Size; uint8_t pad_52[2]; float Radius; uint8_t Jump; uint8_t Always; uint8_t pad_5a[6];
    };
    static_assert(offsetof(SegmentQuery,From)==0x20 && offsetof(SegmentQuery,Caster)==0x38 && offsetof(SegmentQuery,Flags)==0x50
        && offsetof(SegmentQuery,Radius)==0x54 && offsetof(SegmentQuery,Jump)==0x58 && sizeof(SegmentQuery)==0x60,"segment query layout");
    using ResolveProc=void* (void* source);
    using SingletonProc=void* (void* view);
    uint8_t flags=(uint8_t)(((((uint8_t)jump&1)<<1)|(projectileTemplate[0x16e]&1))<<1);
    float const unset=3.4028235e38f;
    SegmentQuery query{sweepGrid,((ResolveProc*)sym.eoc__GuidResources__GetFactionContainer)(preview->ProjectileQuerySource),
        ((SingletonProc*)sym.eoc__ProjectileQuery__GetSingleton)(view.data()),preview->ProjectileQueryContext,
        {unset,unset,unset},{unset,unset,unset},casterHandle,targetHandle,target2,flags,size,{0,0},radius,(uint8_t)jump,1,{}};

    // The step callback's captures, in the step's order.
    uint8_t jumpFlag=jump?1:0, hit=0, noCollision=0, roof=0, passed=0;
    uint16_t passThroughByte=projectileTemplate[0x16e];
    uint64_t hitEntity=none, passedEntity=none;
    float hitTime=0.0f;
    entry.EndPosition=launch;
    void* captures[15]={&entry,&jumpFlag,&query,&adjustedAim,&hit,&noCollision,&hitEntity,&passThroughByte,&casterHandle,&roof,
        &sweepGrid,view.data(),&passedEntity,&passed,&hitTime};
    // The function object the step builds: its table points at its own Invoke, Copy and
    // MoveOrFree, and the captures are on the game heap, which MoveOrFree with no destination frees.
    struct GameFunction { void** Table; void* Invoke; void* Copy; void* MoveOrFree; void** Captures; uint64_t Storage[3]; };
    static_assert(offsetof(GameFunction,Captures)==0x20 && sizeof(GameFunction)==0x40,"function layout");
    GameFunction step{nullptr,sym.ecl__SpellPreview__OnProjectileStep,sym.ecl__SpellPreview__ProjectileStepCopy,
        sym.ecl__SpellPreview__ProjectileStepMoveOrFree,static_cast<void**>(GameAllocRaw(sizeof(captures))),{}};
    memcpy(step.Captures,captures,sizeof(captures));
    step.Table=&step.Invoke;
    using MoveOrFreeProc=void* (void** table,void** self,void** destination);

    // The trajectory description of the template, and the game's trajectory object sampling the arc.
    using DescriptionProc=void* (void* description,uint8_t* projectileTemplate);
    alignas(16) uint8_t description[0x60]{};
    ((DescriptionProc*)sym.eoc__ProjectileTrajectory__InitDescription)(description,projectileTemplate);
    struct Trajectory { void* VMT; void* Math; void* Points; uint32_t Capacity; uint32_t Size; uint64_t SampleCount; };
    static_assert(offsetof(Trajectory,Points)==0x10 && offsetof(Trajectory,SampleCount)==0x20,"trajectory layout");
    Trajectory trajectory{sym.eoc__ProjectileTrajectory__VMT,nullptr,nullptr,0,0,0};
    auto slots=reinterpret_cast<void* const*>(sym.eoc__ProjectileTrajectory__VMT);
    using DestroyProc=void* (Trajectory* self,uint32_t flags);
    using InitProc=void* (Trajectory* self,void* description,uint64_t sampleCount);
    using SampleProc=void (Trajectory* self,glm::vec3 const* from,glm::vec3 const* to,void* physics,GameFunction* step,float maxTime);
    ((InitProc*)slots[1])(&trajectory,description,10);
    ((SampleProc*)slots[3])(&trajectory,&launch,&aim,physics,&step,1.0f);
    ((DestroyProc*)slots[0])(&trajectory,0);
    ((MoveOrFreeProc*)step.MoveOrFree)(step.Table,step.Table,nullptr);
    // The description's cleanup, as the game's own checks release it (FUN_141f5cd00).
    if(description[0x4C]==2) {
        auto id=*reinterpret_cast<uint32_t const*>(description+0x44);
        if(id!=0xFFFFFFFF) FixedString::StaticDecRef(id);
    }

    // The step's verdict.
    auto& end=entry.EndPosition;
    entry.BlockedByRoof=entry.BlockedByRoof||roof;
    entry.PathInterrupted=entry.PathInterrupted||entry.BlockedByRoof;
    if(!entry.PathInterrupted) {
        bool atTarget=live(targetHandle)&&hitEntity==targetHandle;
        if(!atTarget) {
            glm::vec3 d=aim-end;
            if(d.x*d.x+d.y*d.y+d.z*d.z>tolerance*tolerance) {
                using ChasmProc=bool (void* grid,glm::vec3 const* position);
                using TileProc=uint64_t* (void* grid,uint64_t* flags,glm::vec3 const* position);
                if(!((ChasmProc*)sym.eoc__AiGrid__IsNearChasm)(aiGrid,&aim)) entry.PathInterrupted=true;
                else {
                    uint64_t tile=0;
                    auto tileFlags=((TileProc*)sym.eoc__AiGrid__GetTileFlags)(aiGrid,&tile,&end);
                    if(((*tileFlags>>54)&1)==0) entry.PathInterrupted=true;
                }
            }
        }
    }
    uint64_t reached=passed?passedEntity:(hit?hitEntity:targetHandle);
    if(live(reached)&&!helpers->GetComponent<bg3se::TransformComponent>(EntityHandle{reached})) reached=none;
    uint64_t blocker=none;
    if(live(targetHandle)&&reached==targetHandle) entry.ReachesTarget=true;
    else if(live(hitEntity)) {
        using BlockableProc=uint8_t (void* world,uint64_t const* entity);
        using BlockerProc=bool (void* view,uint64_t const* entity,uint8_t blockable);
        auto blockable=((BlockableProc*)sym.eoc__CanBlockProjectiles)(world,&hitEntity);
        if(((BlockerProc*)sym.eoc__IsProjectileBlocker)(view.data(),&hitEntity,blockable)) blocker=hitEntity;
    }

    lua_createtable(L,0,9);
    lua::setfield(L,"Interrupted",entry.PathInterrupted);
    lua::setfield(L,"BlockedByRoof",entry.BlockedByRoof);
    lua::setfield(L,"ReachesTarget",entry.ReachesTarget);
    lua::setfield(L,"Launch",launch);
    lua::setfield(L,"Aim",aim);
    lua::setfield(L,"End",end);
    if(blocker!=none) lua::setfield(L,"Blocker",EntityHandle{blocker});
    if(IsUsableHandle(hitEntity)) lua::setfield(L,"Hit",EntityHandle{hitEntity});
    lua::setfield(L,"Template",templateName);
    return 1;
}
// What a creature would make of a spot, by the game's own tests (read on bg3_dx11, Patch 8).
// Obscurity is the light at position, 1 clear, 2 lightly, 3 heavily obscured (ObscuredState):
// the function behind the cursor's sun (ecl::GetObscuredStateAtPosition, from the observer's
// level); it depends on the position alone. With target, the character that would stand
// there: InPyramid is the observer's sight cone within its range, prepared as the Thoth
// condition IsInSightPyramid prepares it (SightData's Sight, FOV and VerticalFOV, the
// Transform's feet and facing); LineOfSight is the sight check the attack of opportunity
// preview makes from each observer to the mover (eoc::HasLineOfSight, mask 0x1055, with the
// observer's eye height and the target's bound). Also Distance from the observer's feet, and
// Sight, FOV, VerticalFOV and DarkvisionRange for the caller's rule. Read-only.
// Or nil and the reason: "missing symbol <name>", "no world", "observer is not a live entity",
// "target is not a live entity", "invalid position", "observer has no level",
// "observer has no transform", "observer has no sight data", "no spell preview system",
// "level table is empty", "observer's level not loaded".
UserReturn SightAt(lua_State* L,EntityHandle observer,glm::vec3 position,std::optional<EntityHandle> target) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({
        {sym.ecl__GetObscuredStateAtPosition,"ecl::GetObscuredStateAtPosition"},
        {sym.eoc__IsInSightPyramid,"eoc::IsInSightPyramid"},{sym.eoc__HasLineOfSight,"eoc::HasLineOfSight"},
        {sym.ecl__GetEntityLevel,"ecl::GetEntityLevel"}})) return fail(STDString("missing symbol ")+missing);
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    if(!world->IsValid(observer)) return fail("observer is not a live entity");
    if(target && !world->IsValid(*target)) return fail("target is not a live entity");
    if(!IsFinite(position)) return fail("invalid position");
    auto level=helpers->GetComponent<bg3se::LevelComponent>(observer);
    if(!level) return fail("observer has no level");

    using ObscuredProc=uint8_t (FixedString const* level,glm::vec3 const* position);
    uint8_t obscurity=((ObscuredProc*)sym.ecl__GetObscuredStateAtPosition)(&level->LevelName,&position);
    if(!target) {
        lua_createtable(L,0,1);
        lua::setfield(L,"Obscurity",(int)obscurity);
        return 1;
    }

    auto transform=helpers->GetComponent<bg3se::TransformComponent>(observer);
    if(!transform) return fail("observer has no transform");
    auto sight=helpers->GetComponent<bg3se::sight::DataComponent>(observer);
    if(!sight) return fail("observer has no sight data");
    // The Thoth runtime (FUN_141167680): range first, inclusive, from the feet; then the cone,
    // facing -(q * +Z) with q * +Y up, the angles in degrees turned to radians.
    glm::vec3 origin=transform->Transform.Translate;
    glm::quat const& q=transform->Transform.RotationQuat;
    glm::vec3 forward=-(q*glm::vec3(0.0f,0.0f,1.0f));
    glm::vec3 up=q*glm::vec3(0.0f,1.0f,0.0f);
    glm::vec3 offset=position-origin;
    float distance2=glm::dot(offset,offset);
    bool inPyramid=false;
    if(distance2<=sight->Sight*sight->Sight) {
        using PyramidProc=bool (glm::vec3 const* origin,glm::vec3 const* target,glm::vec3 const* forward,glm::vec3 const* up,float fov,float verticalFov);
        inPyramid=((PyramidProc*)sym.eoc__IsInSightPyramid)(&origin,&position,&forward,&up,
            glm::radians(sight->FOV),glm::radians(sight->VerticalFOV));
    }

    // The attack of opportunity check (FUN_141b2d3b0) asks with references that look their
    // components up themselves (+0x80 / +0x40), the level's sight raycaster (the header's
    // CoverManager) and AI grid, and no range or ray options beyond the game's sight mask.
    // The level as ProjectilePathFrom finds it, through the spell preview system's table.
    auto view=WorldView(world);
    uint64_t observerHandle=observer.Handle;
    char const* noLevel=nullptr;
    auto gameLevel=EntityLevel(L,view.data(),&observerHandle,"observer's level not loaded",&noLevel);
    if(!gameLevel) return fail(noLevel);
    alignas(16) uint8_t observerRef[0x90]{};
    *reinterpret_cast<uint64_t*>(observerRef)=observerHandle;
    *reinterpret_cast<void**>(observerRef+0x08)=world;
    *reinterpret_cast<int32_t*>(observerRef+0x70)=-1;
    observerRef[0x80]=1;
    alignas(16) uint8_t targetRef[0x50]{};
    *reinterpret_cast<uint64_t*>(targetRef)=target->Handle;
    *reinterpret_cast<void**>(targetRef+0x08)=world;
    *reinterpret_cast<int32_t*>(targetRef+0x30)=-1;
    targetRef[0x40]=1;
    using SightProc=bool (void* observer,glm::vec3 const* observerPosition,void* target,glm::vec3 const* targetPosition,
        void* raycaster,void* grid,bool altRange,bool thirdRay,uint16_t flags,bool skipRange,bool useBaseSight);
    bool lineOfSight=((SightProc*)sym.eoc__HasLineOfSight)(observerRef,&origin,targetRef,&position,
        gameLevel->CoverManager,gameLevel->AiGrid,false,false,0x1055,false,false);

    lua_createtable(L,0,8);
    lua::setfield(L,"Obscurity",(int)obscurity);
    lua::setfield(L,"InPyramid",inPyramid);
    lua::setfield(L,"LineOfSight",lineOfSight);
    lua::setfield(L,"Distance",std::sqrt(distance2));
    lua::setfield(L,"Sight",sight->Sight);
    lua::setfield(L,"FOV",sight->FOV);
    lua::setfield(L,"VerticalFOV",sight->VerticalFOV);
    lua::setfield(L,"DarkvisionRange",sight->DarkvisionRange);
    return 1;
}

// Ext.Navigation.IllegalInteraction(item): whether taking the item, and using it (opening a
// container, pulling a lever), is a crime, by the game's own client checks: Take from
// ecl::IsItemLegal, the negation the world tooltip shows as IsStealing and the search list as
// HasIllegalInteraction; Use from ecl::IsItemUseLegal, which the context menu asks when taking is
// not legal. Neither depends on who acts: an item counts as someone's only with both
// OwnedAsLoot and OwneeCurrent, an owner outside the party and its recruits, and a template
// without IgnoreGenerics; using it is also legal for IsPublicDomain and for sitting, lying,
// standing, ladders and restraints. The client item (ecl::Item, a proxy the extender does not
// map) is found by its component name and checked against the entity before either call.
// PickUp is the item's own template's CanBePickedUp (the template both checks read): taking is
// only an action on what can be picked up, so a bed or a chest that is illegal "to take" is
// really one to use or to leave alone. Read-only. Or nil and the reason: "missing symbol <name>", "no world", "not a live entity",
// "client item component unknown", "client item is not a proxy (<inline size>)", "not an item",
// "client item names another entity", "item has no template".
// The template fields the game's checks read, at the offsets they read them (+0x56E, +0x570).
static_assert(offsetof(bg3se::ItemTemplate,IsPublicDomain)==0x56E,"ItemTemplate.IsPublicDomain moved");
static_assert(offsetof(bg3se::ItemTemplate,IgnoreGenerics)==0x570,"ItemTemplate.IgnoreGenerics moved");
UserReturn IllegalInteraction(lua_State* L,EntityHandle item) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({
        {sym.ecl__IsItemLegal,"ecl::IsItemLegal"},{sym.ecl__IsItemUseLegal,"ecl::IsItemUseLegal"}}))
        return fail(STDString("missing symbol ")+missing);
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    if(!world->IsValid(item)) return fail("not a live entity");
    auto index=helpers->GetComponentIndex(STDString("ecl::Item"));
    if(!index) return fail("client item component unknown");
    // The game's own size record decides how the component is stored: a proxy keeps a pointer
    // inline and the object outside, as ecl::Character does; anything else is not read.
    auto entry=world->ComponentRegistry_.Get(*index);
    if(!entry || entry->InlineSize!=sizeof(void*) || entry->TotalSize<=entry->InlineSize)
        return fail(STDString("client item is not a proxy (")+std::to_string(entry?entry->InlineSize:0).c_str()+")");
    auto object=static_cast<uint8_t*>(world->GetAndDereferenceRawComponent(item,*index,sizeof(void*)));
    if(!object) return fail("not an item");
    // Both checks read the item's entity at +0x10 and its template at +0x40.
    if(reinterpret_cast<EntityHandle const*>(object+0x10)->Handle!=item.Handle) return fail("client item names another entity");
    auto itemTemplate=*reinterpret_cast<bg3se::ItemTemplate* const*>(object+0x40);
    if(!itemTemplate) return fail("item has no template");
    using LegalProc=bool (void* item);
    bool takeLegal=((LegalProc*)sym.ecl__IsItemLegal)(object);
    bool useLegal=((LegalProc*)sym.ecl__IsItemUseLegal)(object);
    lua_createtable(L,0,3);
    lua::setfield(L,"Take",!takeLegal);
    lua::setfield(L,"Use",!useLegal);
    lua::setfield(L,"PickUp",itemTemplate->CanBePickedUp.Value);
    return 1;
}
// Prepare a world target through vanilla task priority functions, then use the
// controller's native task installation routine. Its next normal update calls
// Enter/Update on the selected task. No OS pointer, synthetic click or placement.
std::tuple<bool,STDString> ActAt(lua_State* L,EntityHandle actor,glm::vec3 point,std::optional<EntityHandle> target,bool moveOnly,std::optional<bool> examine) {
    graph::RequireUpdate(L);
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto character=helpers->GetComponent<ecl::Character>(actor);
    auto refused=[](char const* reason)->std::tuple<bool,STDString> {
        WARN("[world-action] rejected: %s",reason); return {false,STDString(reason)};
    };
    if(!character) return refused("no client character");
    if(!helpers->GetComponent<ClientControlComponent>(actor)) return refused("character is not controlled");
    if(!character->InputController) return refused("no input controller");
    if(!character->InputController->IsActive()) return refused("input controller inactive");
    // A pad chord acts too, while its context is live (PadInput.h).
    if(!CanOwnInput() && !bg3se::pad::GetInput().Owned()) return refused("keyboard or pad input unavailable");
    if(!std::isfinite(point.x)||!std::isfinite(point.y)||!std::isfinite(point.z)) return refused("invalid position");
    auto controller=character->InputController;
    if(moveOnly && controller->PreviewTask && controller->PreviewTask->TaskType==CharacterTaskType::Spell) return refused("spell preview owns movement");
    if(examine.value_or(false)) return refused("examination action unavailable");
    auto manager=input::GetInputManager(); // ClientInput library's input manager
    auto picking=ui::GetPickingHelper(L,1);
    if(!manager) return refused("no input manager");
    if(!picking) return refused("no picking helper for player 1");
    if(!picking->Activated) return refused("picking helper inactive");
    if(manager->CurrentRemap.InputRemapListener) return refused("input remapping active");
    WARN("[world-action] prepare native task player=%u owner=%u move=%d target=%d pos=%.3f,%.3f,%.3f controllerFlags=%u preview=%d running=%d",
        (unsigned)picking->PlayerId,(unsigned)character->OwnerUserID.Id,
        (int)moveOnly,(int)target.has_value(),point.x,point.y,point.z,(unsigned)controller->Flags,
        controller->PreviewTask?(int)controller->PreviewTask->TaskType:-1,
        controller->RunningTask?(int)controller->RunningTask->TaskType:-1);
    auto inner=picking->Inner; auto selection=picking->Selection; auto override=picking->TargetOverride;
    struct Restore {
        PlayerPickingHelper* Helper; PlayerPickingHelperInner Inner;
        std::optional<PlayerPickingInRangeEntity> Selection; std::optional<glm::vec3> Override;
        ~Restore() { Helper->Inner=Inner; Helper->Selection=Selection; Helper->TargetOverride=Override; }
    } restore{picking,inner,selection,override};
    if(auto reason=BuildHover(L,picking,point,moveOnly?std::nullopt:target)) return refused(reason);
    picking->Selection.reset();
    CharacterTask* chosen{};
    int priority=-1;
    // MoveTo's GetPriority refuses in the game's controller mode unless the pad cursor
    // is out (WorldAction.h), so on the pad a movement command evaluates MoveTo with
    // that bit cleared for the evaluation alone. The bit is back before the task is
    // installed and before any update.
    auto padMove=bg3se::navigation::action::PadMoveRoute((uint8_t)controller->Flags,moveOnly);
    for(auto task:controller->Tasks) {
        if(!task || (moveOnly && task->TaskType!=CharacterTaskType::MoveTo)
            || (task->Flags & CharacterTaskFlags::IsDummyTask)!=CharacterTaskFlags{}) continue;
        // These are the game's hover/target constructors, not a copied action
        // classifier. Item use, pickup, loot, dialog and spell retain their
        // normal priorities, target data and validation.
        auto evaluate=[&](char const* via) {
            auto previewPriority=task->GetPriority(-1);
            if(previewPriority<0) return false;
            auto candidate=task->GetExecutePriority(priority);
            auto executable=candidate>priority && task->CanExecute();
            WARN("[world-action] %scandidate type=%d previewPriority=%d executePriority=%d executable=%d",
                via,(int)task->TaskType,previewPriority,candidate,(int)executable);
            if(executable) { chosen=task; priority=candidate; }
            return true;
        };
        if(evaluate("") || !padMove) continue;
        bg3se::navigation::action::ScopedClear<InputControllerFlags> pointer(controller->Flags,InputControllerFlags::ControllerMode);
        evaluate("pad-pointer ");
    }
    if(!chosen) return refused("no executable action for target");
    auto type=chosen->TaskType;
    // Verified client vtable slot 15. SetRunningTask checks CanForceExecute and
    // the old task's exit gate, creates its replacement in Tasks, attaches the
    // chosen instance, and snapshots the start data. Do not call Enter ourselves
    // or assign RunningTask/Ready: the controller owns that lifecycle.
    auto accepted=controller->SetRunningTask(chosen,false);
    WARN("[world-action] native task type=%d priority=%d installed=%d running=%d ready=%d",
        (int)type,priority,(int)accepted,
        controller->RunningTask?(int)controller->RunningTask->TaskType:-1,
        (int)(accepted && controller->RunningTask && controller->RunningTask->IsReady()));
    // Live 2026-11-20 (Nautiloid): loot on a corpse and use on a pod were installed
    // and ready, yet never ran. The picking state above is restored when this call
    // returns, before the task's Enter on the next update, so a task that takes its
    // target from the hover then has none. Report what the installed task holds and
    // give it the target it was chosen for when it holds nothing.
    auto running=controller->RunningTask;
    if(accepted && running && target && !moveOnly) {
        auto give=[&](EntityHandle& slot,char const* name) {
            WARN("[world-action] %s target before=%llx wanted=%llx",name,
                (unsigned long long)slot.Handle,(unsigned long long)target->Handle);
            if(slot.Handle==0 || slot.Handle==EntityHandle::NullHandle) slot=*target;
        };
        switch(running->TaskType) {
        case CharacterTaskType::Loot: give(static_cast<CharacterTask_Loot*>(running)->Target,"loot"); break;
        case CharacterTaskType::ItemUse: give(static_cast<CharacterTask_Item_Use*>(running)->Item,"use"); break;
        case CharacterTaskType::PickUp: give(static_cast<CharacterTask_PickUp*>(running)->Item,"pickup"); break;
        case CharacterTaskType::Dialog: {
            // Live 2026-11-20 (Mirnat, Nautiloid): the dialog task installed with Target set
            // yet never moved or spoke. Its GetPriority fills Target (+0x258) from the hover,
            // but Update requests the dialog with Target2 (+0x250), which only the task's own
            // click handler (vtable slot 17, FUN_141fe6b50) sets, together with Ready (+0xE9),
            // after the same validation. Installing the task skips that click, so do its two
            // writes here for the target GetPriority just accepted.
            static_assert(offsetof(CharacterTask_Dialog,Target2)==0x250,"Dialog Target2 offset");
            static_assert(offsetof(CharacterTask_Dialog,Target)==0x258,"Dialog Target offset");
            static_assert(offsetof(CharacterTask,Ready)==0xE9,"CharacterTask Ready offset");
            auto dialog=static_cast<CharacterTask_Dialog*>(running);
            give(dialog->Target,"dialog");
            give(dialog->Target2,"dialog-confirmed");
            dialog->Ready=true;
            break;
        }
        default: break;
        }
    }
    return {accepted,STDString(accepted?"native task installed":"game rejected task activation")};
}
// Who would attack the mover on its way, by the game's own check behind the marks on a previewed
// walk (ecl::attack_range::TrackingSystem): who can react at all (an enemy with its reaction left,
// in sight, the exceptions of Disengage, Sanctuary and the rest), then each stretch of the way in
// turn, from the point from through way (a list of vec3), as a walk. Any way can be asked about, not
// only the one the game previews. Returns a list of {Entity, Stretch}: each attacker once, with the
// number of the stretch in way where it attacks first. Empty when nobody does. Or nil and the reason.
UserReturn GetOpportunityAttacks(lua_State* L,EntityHandle mover,glm::vec3 from,bg3se::lua::AnyRef way) {
    graph::RequireUpdate(L);
    auto fail=[L](STDString const& reason) { lua::push(L,nullptr); lua::push(L,reason); return 2; };
    auto const& sym=GetStaticSymbols();
    if(auto missing=MissingSymbol({{sym.ecl__AttackRange__GetReactors,"ecl::AttackRange::GetReactors"},
        {sym.ecl__AttackRange__CheckStretch,"ecl::AttackRange::CheckStretch"}})) return fail(STDString("missing symbol ")+missing);
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto world=helpers->GetEntityWorld();
    if(!world) return fail("no world");
    if(!IsUsableHandle(mover.Handle) || !world->IsValid(mover)) return fail("mover is not a live entity");
    auto tracking=helpers->GetSystem<ecl::attack_range::TrackingSystem>();
    if(!tracking) return fail("no attack range system");
    auto const& managers=tracking->Managers;
    for(auto index:{0,1,2,3,5}) if(!managers[index]) return fail("attack range system not ready");

    if(lua_type(L,way.Index)!=LUA_TTABLE) return fail("way must be a list of positions");
    constexpr int MaxStretches=512;
    auto stretches=(int)std::min<size_t>(lua_rawlen(L,way.Index),MaxStretches);
    if(!IsFinite(from)) return fail("invalid position");
    std::vector<glm::vec3> points;
    for(int i=1;i<=stretches;++i) {
        lua_rawgeti(L,way.Index,i);
        points.push_back(bg3se::lua::get<glm::vec3>(L,-1)); lua_pop(L,1);
        if(!IsFinite(points.back())) return fail("invalid position");
    }

    // The game's own arrays: it allocates them, and its system frees them as done here.
    struct GameArray { void* Buffer; int32_t Capacity; int32_t Size; };
    // One attack: the attacker's place, the mark's two angles and how far on, the attacker, the reaction.
    struct Attack { glm::vec3 Position; float Yaw; float Pitch; float Length; uint64_t Attacker; uint64_t Reaction; };
    static_assert(sizeof(GameArray)==0x10 && sizeof(Attack)==0x28 && offsetof(Attack,Attacker)==0x18,"attack range layouts");
    using ReactorsProc=void* (GameArray* reactors,void* view,void* manager3,void* manager2,void* manager5,uint64_t const* mover);
    using StretchProc=void (void* view,void* manager1,void* manager0,void* manager3,void* manager2,void* manager5,
        uint64_t const* mover,glm::vec3 const* from,glm::vec3 const* to,uint8_t kind,GameArray const* reactors,GameArray* attacks);
    auto view=WorldView(world);
    uint64_t handle=mover.Handle;
    GameArray reactors{}, attacks{};
    ((ReactorsProc*)sym.ecl__AttackRange__GetReactors)(&reactors,view.data(),managers[3],managers[2],managers[5],&handle);
    lua_newtable(L);
    int count=0;
    if(reactors.Size>0) {
        auto last=from;
        for(int i=0;i<stretches;++i) {
            constexpr uint8_t Walk=0;
            auto known=attacks.Size;
            ((StretchProc*)sym.ecl__AttackRange__CheckStretch)(view.data(),managers[1],managers[0],managers[3],managers[2],
                managers[5],&handle,&last,&points[i],Walk,&reactors,&attacks);
            last=points[i];
            // An attacker already in the array is not added again.
            for(auto at=known;at<attacks.Size;++at) {
                lua_createtable(L,0,2);
                lua::setfield(L,"Entity",EntityHandle{static_cast<Attack*>(attacks.Buffer)[at].Attacker});
                lua::setfield(L,"Stretch",i+1);
                lua_rawseti(L,-2,++count);
            }
        }
    }
    if(attacks.Buffer) GameFree(attacks.Buffer);
    if(reactors.Buffer) GameFree(reactors.Buffer);
    return 1;
}
// The hover for a point and an optional target, as ActAt builds it, written for this
// frame. Called from a PickingHelper post-update, after the game rebuilt the hover
// from the physical pointer, so the game's own click or menu button that follows
// names this target. The controller selection is left as it is. No RequireUpdate: that
// post-update runs outside the client update callback, so the check would always refuse.
// point is the target's floor. The hit itself is put where the pad's target cycle puts it, on
// the target's body (WorldAction.h: AimHoverAtBody); the answer says when the game's point is
// not to be had and the floor is aimed at.
std::tuple<bool,STDString> WriteHover(lua_State* L,glm::vec3 point,std::optional<EntityHandle> target) {
    auto picking=ui::GetPickingHelper(L,1);
    if(!picking) return {false,STDString("no picking helper for player 1")};
    if(!picking->Activated) return {false,STDString("picking helper inactive")};
    if(auto reason=BuildHover(L,picking,point,target)) return {false,STDString(reason)};
    if(!target) return {true,STDString("hover written")};
    auto helpers=&State::FromLua(L)->GetEntitySystemHelpers();
    auto kind=bg3se::navigation::action::ClassifyHit(helpers->GetComponent<ecl::Character>(*target)!=nullptr,
        helpers->GetRawComponent(*target,ExtComponentType::Death)!=nullptr);
    auto found=bg3se::navigation::action::AimHoverAtBody(picking->Inner,*target,point,kind,[&](glm::vec3& aim) {
        return AimPointOf(helpers->GetEntityWorld(),target->Handle,aim);
    });
    return {true,STDString(found?"hover written":"hover written, aimed at the floor: no aim point from the game")};
}
void RegisterNavigationLib() {
    DECLARE_MODULE(Navigation,Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(CanOwnInput)
    MODULE_FUNCTION(SetInputContext)
    MODULE_FUNCTION(ResetInput)
    MODULE_FUNCTION(PollInput)
    MODULE_FUNCTION(GetHeldInput)
    MODULE_FUNCTION(SetAudioActive)
    MODULE_FUNCTION(PlayCue)
    MODULE_FUNCTION(SetTone)
    MODULE_FUNCTION(SetLoopCue)
    MODULE_FUNCTION(StopAudio)
    MODULE_FUNCTION(GetAudioStatus)
    MODULE_FUNCTION(SampleSurface)
    MODULE_FUNCTION(SampleTile)
    MODULE_FUNCTION(GetSurfaceTemplates)
    MODULE_FUNCTION(GetShroud)
    MODULE_FUNCTION(GetSubgridInfo)
    MODULE_FUNCTION(ActAt)
    MODULE_FUNCTION(WriteHover)
    MODULE_FUNCTION(GetHitChance)
    MODULE_FUNCTION(ValidateFrom)
    MODULE_FUNCTION(ProjectilePathFrom)
    MODULE_FUNCTION(GetOpportunityAttacks)
    MODULE_FUNCTION(SightAt)
    MODULE_FUNCTION(IllegalInteraction)
    END_MODULE()
}
END_NS()
