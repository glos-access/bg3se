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
// and cloud surfaces and its floor heights, in a table of its own. Ext.Level.GetTileDebugInfo
// fills one shared record and returns it unchanged when no tile is found, so a miss read as
// the tile asked before; here a miss is nil and why. A blocked tile is an answer, not a refusal.
UserReturn SampleTile(lua_State* L,glm::vec3 position) {
    graph::RequireUpdate(L); auto grid=lua::level::GetAiGrid(L);
    AiSubgrid* subgrid{}; AiTilePos tilePos{}; AiGridTile const* tile{};
    if(!grid || !grid->ToTilePos(AiGrid::ToWorldPos(position),subgrid,tilePos,tile) || !tile || !subgrid) {
        lua::push(L,nullptr); lua::push(L,STDString("no navigation tile")); return 2;
    }
    lua_createtable(L,0,5);
    lua::setfield(L,"Flags",tile->Flags.GetFlags());
    lua::setfield(L,"GroundSurface",tile->Flags.GetGroundSurface());
    lua::setfield(L,"CloudSurface",tile->Flags.GetCloudSurface());
    lua::setfield(L,"MinHeight",subgrid->Translate.y+tile->GetLocalMinHeight());
    lua::setfield(L,"MaxHeight",subgrid->Translate.y+tile->GetLocalMaxHeight());
    return 1;
}
// Committed, readable memory of at least size bytes. The shroud chain below uses
// offsets reversed from the executable, so every link is checked before reading.
static bool Readable(void const* p,size_t size) {
    if(!p) return false;
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(p,&info,sizeof(info)) || info.State!=MEM_COMMIT) return false;
    if(info.Protect&(PAGE_NOACCESS|PAGE_GUARD)) return false;
    auto end=(uint8_t const*)info.BaseAddress+info.RegionSize;
    return (uint8_t const*)p+size<=end;
}
template<class T> static T ReadAt(void const* base,size_t offset) {
    T value{}; memcpy(&value,(uint8_t const*)base+offset,sizeof(T)); return value;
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
    if(!level || !Readable(level,0xC0)) return fail("no client level");
    auto owner=ReadAt<uint8_t*>(level,0xB8);
    if(!Readable(owner,0x50)) return fail("no shroud owner");
    auto data=ReadAt<uint8_t*>(owner,0x48);
    if(!Readable(data,0x18)) return fail("no shroud data");
    auto map=ReadAt<HashMap<int32_t,uint8_t*>*>(data,0x10);
    if(!Readable(map,sizeof(HashMap<int32_t,uint8_t*>))) return fail("no shroud map");
    auto entry=map->try_get(-1);
    if(!entry || !Readable(*entry,0x48)) return fail("no shroud grid");
    auto grid=*entry;
    auto scale=ReadAt<float>(grid,0x0C); auto cells=ReadAt<uint8_t*>(grid,0x10);
    auto size=ReadAt<uint64_t>(grid,0x18);
    auto width=ReadAt<int32_t>(grid,0x20), height=ReadAt<int32_t>(grid,0x24);
    auto stride=ReadAt<int32_t>(grid,0x38);
    if(!(scale>0) || width<=0 || height<=0 || stride<=0 || stride>16
        || size!=(uint64_t)width*height*stride || size>(64ull<<20) || !Readable(cells,size))
        return fail("unexpected shroud layout");
    STDString packed; packed.resize((size_t)width*height);
    for(size_t i=0;i<packed.size();i++) packed[i]=(char)cells[i*stride];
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
// The hover for a point and an optional target, as ActAt builds it, written for this
// frame. Called from a PickingHelper post-update, after the game rebuilt the hover
// from the physical pointer, so the game's own click or menu button that follows
// names this target. The controller selection is left as it is. No RequireUpdate: that
// post-update runs outside the client update callback, so the check would always refuse.
std::tuple<bool,STDString> WriteHover(lua_State* L,glm::vec3 point,std::optional<EntityHandle> target) {
    auto picking=ui::GetPickingHelper(L,1);
    if(!picking) return {false,STDString("no picking helper for player 1")};
    if(!picking->Activated) return {false,STDString("picking helper inactive")};
    if(auto reason=BuildHover(L,picking,point,target)) return {false,STDString(reason)};
    return {true,STDString("hover written")};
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
    END_MODULE()
}
END_NS()
