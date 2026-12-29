#include <Extender/Client/GraphInput.h>
#include <Extender/Client/PadInput.h>
#include <Extender/Client/GraphValue.h>
#include <NsGui/BaseButton.h>

// Included after ClientUI/Module.inl: shares SE's Noesis reflection/cache and
// value conversion without adding another engine type database.

BEGIN_NS(graph)

// What GraphInput.h's UpdateScope holds: each element once, in the order it was handed out.
struct HandedOut {
    std::vector<Noesis::Ptr<Noesis::BaseRefCounted>> held;
    std::unordered_set<Noesis::BaseRefCounted const*> seen;
};

HandedOut& GetHandedOut() { static HandedOut handedOut; return handedOut; }

// The lock the UI manager's frame update takes around each of its steps (0x1420c2fd0 enters
// [rcx+198h] before the collections, properties and predicates managers).
#if !defined(__APPLE__)
static_assert(offsetof(ui::NoesisUIManager, CS_) == 0x198);
#endif

thread_local CRITICAL_SECTION* InterfaceLock{ nullptr };
thread_local bool InterfaceBusy{ false };

// The update runs Lua, so it holds the client Lua state while it waits here. The frame update
// can hold this lock while it waits for that same Lua state: a mod's UI event handler (MCM's
// main menu button, 2026-12-12) is called from it, and any press on the main menu froze the game
// with the frame update in DummyDelegate::Handler -> IncLuaRefs and the update here. So the wait
// is bounded: past it the rest of this update leaves the interface alone (InterfaceBusy), its
// Lua returns, the handler runs, and the next update takes the lock as usual.
bool LockInterface()
{
    if (InterfaceLock || !InClientUpdate) return true;
    if (InterfaceBusy) return false;
    auto resources = GetStaticSymbols().ls__gGlobalResourceManager;
    if (!resources || !*resources || !(*resources)->UI) return true;
    auto lock = &(*resources)->UI->NoesisUIManager.CS_;
    auto until = GetTickCount64() + 150;
    while (!TryEnterCriticalSection(lock)) {
        if (GetTickCount64() >= until) {
            InterfaceBusy = true;
            static uint64_t said = 0;
            if (GetTickCount64() - said > 10000) {
                said = GetTickCount64();
                WARN("[graph] The interface stayed locked past 150 ms; this update leaves it alone");
            }
            return false;
        }
        Sleep(0);
    }
    InterfaceLock = lock;
    return true;
}

void ClearInterfaceBusy() { InterfaceBusy = false; }

void UnlockInterface()
{
    if (!InterfaceLock) return;
    LeaveCriticalSection(InterfaceLock);
    InterfaceLock = nullptr;
}

InterfaceUnlocked::InterfaceUnlocked()
    : wasLocked(InterfaceLock != nullptr)
{
    UnlockInterface();
}

InterfaceUnlocked::~InterfaceUnlocked()
{
    if (wasLocked) LockInterface();
}

void HoldHandedOut(Noesis::BaseObject const* object)
{
    LockInterface();
    // Boxed values, event arguments and types are no counted objects; there is nothing to hold.
    if (!Noesis::TypeHelpers::IsDescendantOf(object->GetClassType(),
        Noesis::gStaticSymbols.TypeClasses.BaseRefCounted.Type)) return;
    auto counted = static_cast<Noesis::BaseRefCounted const*>(object);
    // An object without a reference is being built or torn down; holding it would destroy it.
    if (counted->GetNumReferences() < 1) return;
    auto& handedOut = GetHandedOut();
    if (!handedOut.seen.insert(counted).second) return;
    handedOut.held.emplace_back(const_cast<Noesis::BaseRefCounted*>(counted));
}

void ReleaseHandedOut()
{
    auto& handedOut = GetHandedOut();
    // The last handed out goes first, so a child is let go before the parent that held it.
    while (!handedOut.held.empty()) {
        auto& last = handedOut.held.back();
        if (last->GetNumReferences() == 1) {
            // Only this hold was left: without it, a read of this element in the update would
            // have gone into freed memory. Said once per element class.
            static std::unordered_set<Noesis::TypeClass const*> noted;
            auto type = last->GetClassType();
            if (noted.insert(type).second)
                WARN("[graph] Held a %s past the end of its screen until the update was over", type->GetName());
        }
        handedOut.held.pop_back();
    }
    handedOut.seen.clear();
}

END_NS()

/// <lua_module>Graph</lua_module>
BEGIN_NS(ecl::lua::graph)

bool IsAvailable()
{
    auto const& s = GetStaticSymbols();
    return s.Noesis__UIElement__Focus && s.Noesis__UIElement__RaiseEvent
        && s.Noesis__FrameworkElement__BringIntoView && s.Noesis__MouseEventArgs__Ctor
        && s.Noesis__ItemsControl__BringItemIntoView;
}

bool IsA(Noesis::BaseObject const* object, char const* name)
{
    for (auto type = object->GetClassType(); type; type = type->GetBase())
        if (strcmp(type->GetName(), name) == 0) return true;
    return false;
}

void RequireUpdate(lua_State* L)
{
    if (!bg3se::graph::InClientUpdate) {
        luaL_error(L, "Ext.Graph UI access requires the client update callback");
    }
    if (!bg3se::graph::LockInterface()) {
        luaL_error(L, "Ext.Graph: the interface is busy in this update");
    }
}

// Whether calls into the interface library are possible at all. The Mac game exports the library's
// functions; before the interface has its canvas a call into it brings the game down.
bool HasInterface()
{
#if defined(__APPLE__)
    auto resources = GetStaticSymbols().ls__gGlobalResourceManager;
    return resources && *resources && (*resources)->UI && (*resources)->UI->NoesisUIManager.MainCanvas;
#else
    return GetStaticSymbols().Noesis__Reflection__Data && GetStaticSymbols().Noesis__SymbolManager__Data;
#endif
}

void RequireUI(lua_State* L)
{
    RequireUpdate(L);
    if (!HasInterface())
        luaL_error(L, "Noesis reflection mappings are unavailable");
    Noesis::gStaticSymbols.Initialize();
}

Noesis::FrameworkElement* GetRoot(lua_State* L)
{
    RequireUpdate(L);
    auto resources = GetStaticSymbols().ls__gGlobalResourceManager;
    if (!resources || !*resources || !(*resources)->UI || !HasInterface())
        return nullptr;
    Noesis::gStaticSymbols.Initialize();
    return (*resources)->UI->NoesisUIManager.MainCanvas;
}

void* FinalStorage(Noesis::StoredValue const* value)
{
    if (!value->flags.isInitialized) return nullptr;
    if (!value->flags.isComplex) return value->value.simple;
    auto complex = value->value.complex;
    if (value->flags.isCoerced) return complex->coerced;
    if (value->flags.isAnimated) return complex->animated;
    return complex->base; // evaluated binding result, including expressions
}

// The value an element stores for a dependency property, or nil where it stores none.
void PushDependency(lua_State* L, Noesis::BaseObject const* object, Noesis::DependencyProperty const* property, FixedString name)
{
    auto dependency = static_cast<Noesis::DependencyObject const*>(object);
    auto stored = dependency->mValues.Find(property);
    if (stored == dependency->mValues.End() || !stored->value->flags.isInitialized) {
        lua::push(L, nullptr);
        return;
    }
    if (name == FixedString("IsChecked") && IsA(object, "ToggleButton")) {
        // The game stores ToggleButton.IsChecked as Nullable<bool>.
        // Generic SE conversion does not support this dependency type.
        auto value = bg3se::graph::ReadNullableBoolean(FinalStorage(stored->value));
        if (value.has_value()) lua::push(L, *value);
        else lua::push(L, nullptr);
        return;
    }
    auto symbol = property->GetName();
    Noesis::StoredValueHelpers::PushValue(L, property->GetType(),
        FinalStorage(stored->value), object->GetClassType(), &symbol);
}

UserReturn Read(lua_State* L, Noesis::BaseObject const* object, FixedString name)
{
    RequireUI(L);
    auto const& cls = Noesis::gClassCache.GetClass(object->GetClassType());
    auto prop = cls.Names.try_get(name);
    bool found = prop && (prop->Property || prop->DepProperty);
    lua::push(L, found);
    if (!found) {
        lua::push(L, nullptr);
    } else if (prop->Property) {
        Noesis::ObjectHelpers::GetProperty(L, object, prop->Property);
    } else {
        PushDependency(L, object, prop->DepProperty, name);
    }
    return 2;
}

// An attached property is registered on the class that owns it, not on the element that carries
// it: the row and column an ls:LSGrid gives each cell (LSGrid.Row, LSGrid.Column) are found
// through the grid. Read(cell, "Row") cannot name them.
UserReturn ReadAttached(lua_State* L, Noesis::BaseObject const* object, Noesis::BaseObject const* owner, FixedString name)
{
    RequireUI(L);
    auto const& cls = Noesis::gClassCache.GetClass(owner->GetClassType());
    auto prop = cls.Names.try_get(name);
    bool found = prop && prop->DepProperty && Noesis::TypeHelpers::IsDescendantOf(object->GetClassType(),
        Noesis::gStaticSymbols.TypeClasses.DependencyObject.Type);
    lua::push(L, found);
    if (!found) lua::push(L, nullptr);
    else PushDependency(L, object, prop->DepProperty, name);
    return 2;
}

UserReturn Children(lua_State* L, Noesis::Visual const* object)
{
    RequireUI(L);
    lua_newtable(L);
    int index = 0;
    auto append = [&](Noesis::Visual* child) {
        if (child) {
            lua::MakeObjectRef(L, child);
            lua_rawseti(L, -2, ++index);
        }
    };
    auto count = Noesis::VisualHelpers::GetVisualChildrenCount(L, object);
    if (count > 16000) return luaL_error(L, "Graph visual child limit exceeded");
    for (uint32_t i = 1; i <= count; ++i) append(Noesis::VisualHelpers::GetVisualChild(object, i));
    if (Noesis::TypeHelpers::IsDescendantOf(object->GetClassType(), Noesis::gStaticSymbols.TypeClasses.FrameworkElement.Type)) {
        auto framework = static_cast<Noesis::FrameworkElement const*>(object);
        count = Noesis::FrameworkElementHelpers::GetLogicalChildrenCount(framework);
        if (count > 16000) return luaL_error(L, "Graph logical child limit exceeded");
        for (uint32_t i = 0; i < count; ++i) {
            // GetLogicalChild returns an owning Ptr, held here while the child is looked at.
            // A child that only this Ptr holds is no part of the tree and is destroyed when
            // the Ptr goes, so it is never handed out: 2026-12-04 one was, the walk went into
            // it, and the game stopped on a pure virtual call (pinning a radial tooltip).
            Noesis::Ptr<Noesis::BaseComponent> child = framework->GetLogicalChild(i);
            if (!child) continue;
            if (Noesis::ObjectHelpers::GetNumReferences(child.GetPtr()) <= 1) {
                static std::unordered_set<Noesis::TypeClass const*> noted;
                if (noted.insert(framework->GetClassType()).second)
                    WARN("[graph] Children: left out a logical child nothing else holds, under %s",
                        framework->GetClassType()->GetName());
                continue;
            }
            if (Noesis::TypeHelpers::IsDescendantOf(child->GetClassType(), Noesis::gStaticSymbols.TypeClasses.Visual.Type))
                append(static_cast<Noesis::Visual*>(child.GetPtr()));
        }
    }
    return 1;
}

// One step up the visual tree, nil at its root. A line of text often sits inside the element
// that carries its tooltip (a feature row's Border); the pointer's tooltip is found the same way,
// from the element under it upwards.
UserReturn Parent(lua_State* L, Noesis::Visual const* object)
{
    RequireUI(L);
    auto parent = Noesis::VisualHelpers::GetVisualParent(object);
    if (parent) lua::MakeObjectRef(L, parent);
    else lua::push(L, nullptr);
    return 1;
}

// Where the game believes the mouse is, as its UI manager keeps it: whether the pointer is over
// the interface (MouseOverUI; PointOverUI for the pad's point), the last mouse position in window
// pixels and in the view, the window size, and the element directly under the pointer, or nil.
// A click on the world goes to the interface instead while the pointer rests on it, and the OS
// pointer of a keyboard player rests wherever it was left. The offsets are the extender's own
// (NoesisUIManager); the game's reset of that state (0x1420c2d60 in Patch 8 HF10) clears
// DirectlyOver, MouseOverUI and PointOverUI together at the same offsets.
UserReturn MouseOver(lua_State* L)
{
    RequireUI(L);
    auto resources = GetStaticSymbols().ls__gGlobalResourceManager;
    if (!resources || !*resources || !(*resources)->UI) {
        lua::push(L, nullptr);
        lua::push(L, "no UI manager");
        return 2;
    }
    auto const& ui = (*resources)->UI->NoesisUIManager;
    lua_createtable(L, 0, 11);
    lua::setfield(L, "OverUI", ui.MouseOverUI != 0);
    lua::setfield(L, "PointOverUI", ui.PointOverUI != 0);
    lua::setfield(L, "MouseX", ui.LastMouseX);
    lua::setfield(L, "MouseY", ui.LastMouseY);
    lua::setfield(L, "ViewX", ui.ViewMousePosition[0]);
    lua::setfield(L, "ViewY", ui.ViewMousePosition[1]);
    lua::setfield(L, "Width", ui.ScreenWidth);
    lua::setfield(L, "Height", ui.ScreenHeight);
    // The game's own pointer (GameCursor), which the view position follows every frame.
    auto cursorRef = GetStaticSymbols().ls__gCursor;
    if (cursorRef && *cursorRef) {
        lua::setfield(L, "CursorX", (*cursorRef)->Position.x);
        lua::setfield(L, "CursorY", (*cursorRef)->Position.y);
    }
    auto over = static_cast<Noesis::BaseObject*>(ui.DirectlyOver);
    if (over && Noesis::TypeHelpers::IsDescendantOf(over->GetClassType(), Noesis::gStaticSymbols.TypeClasses.Visual.Type)) {
        lua::MakeObjectRef(L, static_cast<Noesis::Visual*>(over));
        lua_setfield(L, -2, "Element");
    }
    return 1;
}

struct ObjectValue {
    Noesis::Type const* Type{};
    void* Value{};
};

ObjectValue ReadObject(Noesis::BaseObject const* object, FixedString name)
{
    auto const& cls = Noesis::gClassCache.GetClass(object->GetClassType());
    auto prop = cls.Names.try_get(name);
    if (!prop) return {};
    auto const& types = Noesis::gStaticSymbols.Types;
    if (prop->Property) {
        auto type = prop->Property->GetContentType();
        auto kind = type->GetClassType();
        if (kind == types.TypePtr.Type) {
            auto value = static_cast<Noesis::Ptr<Noesis::BaseRefCounted> const*>(prop->Property->Get(object));
            return {static_cast<Noesis::TypePtr const*>(type)->GetStaticContentType(), value->GetPtr()};
        }
        if (kind == types.TypePointer.Type) {
            void* value{};
            prop->Property->GetCopy(object, &value);
            return {static_cast<Noesis::TypePointer const*>(type)->GetStaticContentType(), value};
        }
        if (type == types.ICommand.Type) {
            return {type, *static_cast<void* const*>(prop->Property->Get(object))};
        }
        return {};
    }
    if (!prop->DepProperty) return {};
    auto dependency = static_cast<Noesis::DependencyObject const*>(object);
    auto stored = dependency->mValues.Find(prop->DepProperty);
    return {prop->DepProperty->GetType(), stored == dependency->mValues.End()
        ? nullptr : FinalStorage(stored->value)};
}

Noesis::ICommand const* Command(ObjectValue value)
{
    if (!value.Type || !value.Value) return nullptr;
    if (value.Type == Noesis::gStaticSymbols.Types.ICommand.Type)
        return static_cast<Noesis::ICommand const*>(value.Value);
    if (Noesis::TypeHelpers::IsDescendantOf(value.Type, Noesis::gStaticSymbols.TypeClasses.BaseObject.Type)) {
        auto object = static_cast<Noesis::BaseObject const*>(value.Value);
        if (Noesis::TypeHelpers::IsDescendantOf(object->GetClassType(), Noesis::gStaticSymbols.TypeClasses.BaseCommand.Type))
            return static_cast<Noesis::BaseCommand const*>(object);
    }
    return nullptr;
}

// Access the inherited virtual through its member pointer. No synthetic object,
// absolute vtable index or statically bound BaseButton call is involved.
// SDK slot 0x478 was checked against LSButton::OnClick in both game binaries.
struct ButtonAccess : Noesis::BaseButton {
    static void Click(Noesis::BaseButton* control) { (control->*&ButtonAccess::OnClick)(); }
};

bool Enabled(lua_State* L, Noesis::FrameworkElement* control)
{
    Read(L, control, FixedString("IsEnabled"));
    bool enabled = !lua_isboolean(L, -1) || lua_toboolean(L, -1);
    lua_pop(L, 2);
    return enabled;
}

bool Activate(lua_State* L, Noesis::FrameworkElement* control)
{
    RequireUI(L);
    auto reject = [&](char const* reason) {
        ERR("[graph] Activate rejected: type=%s reason=%s", control->GetClassType()->GetName(), reason);
        return false;
    };
    if (!IsAvailable()) return reject("native UI mappings unavailable");
    if (!control->mView) return reject("control detached from view");
    // Noesis::BaseButton is registered as ButtonBase in BG3's reflection table.
    // The C++ spelling does not occur in the live class hierarchy.
    if (!IsA(control, "ButtonBase")) return reject("control is not a ButtonBase");
    if (!Enabled(L, control)) return reject("control disabled");
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    // Includes virtual toggle behavior, Click triggers, the real boxed command
    // parameter, command availability and Larian's SoundID/OverwriteClickSound.
    ButtonAccess::Click(static_cast<Noesis::BaseButton*>(control));
    return true;
}

bool SetControlValue(lua_State* L, Noesis::DependencyObject* control, FixedString name, lua::AnyRef value)
{
    RequireUI(L);
    Noesis::Ptr<Noesis::DependencyObject> keepControl(control);
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto prop = cls.Names.try_get(name);
    if (!prop || !prop->DepProperty || prop->DepProperty->IsReadOnly()) return false;
    auto converted = Noesis::StoredValueHelpers::GetValue(L, prop->DepProperty->GetType(), value);
    if (!converted) return false;
    auto data = converted->IsIntegral ? &converted->Value : converted->Value;
    // The current-value path retains bindings and runs Noesis property-change
    // handlers, including the game's slider/combo SelectionChanged actions.
    prop->DepProperty->GetValueManager()->SetValue(control, prop->DepProperty,
        data, 0, nullptr, nullptr, Noesis::Value::Destination_CurrentValue);
    return true;
}

// Some authored controls are Grids with interaction triggers, not ButtonBase.
// Keep this separate from Activate: the caller must opt into routed mouse input.
bool ClickControl(lua_State* L, Noesis::FrameworkElement* control)
{
    RequireUI(L);
    if (!IsAvailable() || !control->mView || !Enabled(L, control)) return false;
    if (IsA(control, "ButtonBase")) return false; // buttons use their virtual OnClick
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto down = cls.Names.try_get(FixedString("MouseLeftButtonDown"));
    auto up = cls.Names.try_get(FixedString("MouseLeftButtonUp"));
    if (!down || !down->Event || !up || !up->Event) return false;
    auto downEvent = down->Event;
    auto upEvent = up->Event;
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    using Construct = Noesis::MouseEventArgs*(Noesis::MouseEventArgs*, Noesis::BaseComponent*, Noesis::RoutedEvent const*);
    using Raise = void(Noesis::UIElement*, Noesis::RoutedEventArgs const&);
    static_assert(!std::is_polymorphic_v<Noesis::MouseButtonEventArgs>);
    static_assert(std::is_trivially_destructible_v<Noesis::MouseButtonEventArgs>);
    auto const& s = GetStaticSymbols();
    auto dispatch = [&](Noesis::RoutedEvent const* event, Noesis::MouseButtonState state) {
        alignas(Noesis::MouseButtonEventArgs) uint8_t storage[sizeof(Noesis::MouseButtonEventArgs)]{};
        auto args = reinterpret_cast<Noesis::MouseButtonEventArgs*>(storage);
        // Equivalent to the SDK's inline MouseButtonEventArgs constructor:
        // game MouseEventArgs constructor followed by the three derived fields.
        reinterpret_cast<Construct*>(s.Noesis__MouseEventArgs__Ctor)(args, control, event);
        args->changedButton = Noesis::MouseButton_Left;
        args->buttonState = state;
        args->clickCount = 1;
        args->leftButton = state;
        reinterpret_cast<Raise*>(s.Noesis__UIElement__RaiseEvent)(control, *args);
    };
    dispatch(downEvent, Noesis::MouseButtonState_Pressed);
    // A down handler can close or disable its own UI.
    if (!control->mView || !Enabled(L, control)) return true; // the down handler already ran
    dispatch(upEvent, Noesis::MouseButtonState_Released);
    return true;
}

// A command source that is no button (a MenuItem) runs its own Command with its own
// CommandParameter, as its click would. Noesis clicks a MenuItem only under a real pointer,
// and a parameter read into Lua comes back unboxed: the world menu's generated rows
// (ContextActionPressed with the row's ActionId) refused it. Both values are taken where
// Noesis stores them, so the parameter stays the game's own boxed value.
bool RunCommand(lua_State* L, Noesis::FrameworkElement* control)
{
    RequireUI(L);
    auto reject = [&](char const* reason) {
        ERR("[graph] RunCommand rejected: type=%s reason=%s", control->GetClassType()->GetName(), reason);
        return false;
    };
    if (!IsAvailable()) return reject("native UI mappings unavailable");
    if (!control->mView) return reject("control detached from view");
    if (!Enabled(L, control)) return reject("control disabled");
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto stored = [&](char const* name) -> void* {
        auto prop = cls.Names.try_get(FixedString(name));
        if (!prop || !prop->DepProperty) return nullptr;
        auto dependency = static_cast<Noesis::DependencyObject const*>(control);
        auto value = dependency->mValues.Find(prop->DepProperty);
        if (value == dependency->mValues.End() || !value->value->flags.isInitialized) return nullptr;
        return FinalStorage(value->value);
    };
    // Noesis stores a reference value as Ptr<BaseComponent>: the object's start, not its
    // ICommand. A command class derives BaseComponent first and ICommand after it, so the
    // interface is found as DynamicCast finds it, at the offset the class's interface table
    // records. Taken as the interface directly, Execute ran another virtual function and the
    // game ended on the spot (2026-12-04, Talk in the world menu).
    auto object = static_cast<Noesis::BaseComponent*>(stored("Command"));
    if (!object) return reject("no command");
    Noesis::ICommand* command{};
    for (auto cls = object->GetClassType(); cls && !command; cls = cls->GetBase()) {
        for (auto const& ancestor : *Noesis::TypeHelpers::GetInterfaces(cls)) {
            if (ancestor.type == Noesis::gStaticSymbols.Types.ICommand.Type) {
                command = reinterpret_cast<Noesis::ICommand*>(reinterpret_cast<uint8_t*>(object) + ancestor.offset);
                break;
            }
        }
    }
    if (!command) return reject("command object has no ICommand");
    auto parameter = static_cast<Noesis::BaseComponent*>(stored("CommandParameter"));
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    if (!command->CanExecute(parameter)) return reject("command cannot execute");
    command->Execute(parameter);
    return true;
}

// ActiveRoll's boost modifier Grids use MouseDown. Dispatch that authored event
// with real button args; buttons (including the flyout) use Activate instead.
// Keep it distinct from OnClick and MouseLeftButtonDown to avoid double actions.
bool PressControl(lua_State* L, Noesis::FrameworkElement* control)
{
    RequireUI(L);
    if (!IsAvailable() || !control->mView || !Enabled(L, control)) return false;
    if (IsA(control, "ButtonBase")) return false;
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto down = cls.Names.try_get(FixedString("MouseDown"));
    auto up = cls.Names.try_get(FixedString("MouseUp"));
    if (!down || !down->Event || !up || !up->Event) return false;
    auto downEvent = down->Event;
    auto upEvent = up->Event;
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    using Construct = Noesis::MouseEventArgs*(Noesis::MouseEventArgs*, Noesis::BaseComponent*, Noesis::RoutedEvent const*);
    using Raise = void(Noesis::UIElement*, Noesis::RoutedEventArgs const&);
    auto const& s = GetStaticSymbols();
    auto dispatch = [&](Noesis::RoutedEvent const* event, Noesis::MouseButtonState state) {
        alignas(Noesis::MouseButtonEventArgs) uint8_t storage[sizeof(Noesis::MouseButtonEventArgs)]{};
        auto args = reinterpret_cast<Noesis::MouseButtonEventArgs*>(storage);
        reinterpret_cast<Construct*>(s.Noesis__MouseEventArgs__Ctor)(args, control, event);
        args->changedButton = Noesis::MouseButton_Left;
        args->buttonState = state;
        args->clickCount = 1;
        args->leftButton = state;
        reinterpret_cast<Raise*>(s.Noesis__UIElement__RaiseEvent)(control, *args);
    };
    dispatch(downEvent, Noesis::MouseButtonState_Pressed);
    if (!control->mView || !Enabled(L, control)) return true; // the press already ran
    dispatch(upEvent, Noesis::MouseButtonState_Released);
    return true;
}

// The keyboard equivalent of a right click: raise the ContextMenuOpening routed
// event that Noesis' Mouse::OpenContextMenu raises on right button up, so class
// handlers and behaviors (Larian's ContextMenuFillBehavior) see the same event.
// Returns handled and the element whose ContextMenu Noesis would open
// (ContextMenuEventArgs::targetElement). Opening that menu is left to the caller,
// which must check the result; this never moves or clicks the OS mouse.
UserReturn OpenContextMenu(lua_State* L, Noesis::FrameworkElement* control)
{
    RequireUI(L);
    auto fail = [&]() { lua::push(L, false); lua::push(L, nullptr); return 2; };
    if (!IsAvailable() || !control->mView) return fail();
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto opening = cls.Names.try_get(FixedString("ContextMenuOpening"));
    if (!opening || !opening->Event) return fail();
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    using Raise = void(Noesis::UIElement*, Noesis::RoutedEventArgs const&);
    // RoutedEventArgs and ContextMenuEventArgs have no virtual members; their SDK
    // constructors only assign these fields (no Noesis library code is linked).
    static_assert(!std::is_polymorphic_v<Noesis::ContextMenuEventArgs>);
    static_assert(std::is_trivially_destructible_v<Noesis::ContextMenuEventArgs>);
    alignas(Noesis::ContextMenuEventArgs) uint8_t storage[sizeof(Noesis::ContextMenuEventArgs)]{};
    auto args = reinterpret_cast<Noesis::ContextMenuEventArgs*>(storage);
    args->source = control;
    args->routedEvent = opening->Event;
    args->handled = false;
    args->targetElement = nullptr;
    args->cursorLeft = -1.0f;
    args->cursorTop = -1.0f;
    reinterpret_cast<Raise*>(GetStaticSymbols().Noesis__UIElement__RaiseEvent)(control, *args);
    lua::push(L, args->handled);
    if (args->targetElement) lua::MakeObjectRef(L, static_cast<Noesis::BaseObject*>(args->targetElement));
    else lua::push(L, nullptr);
    return 2;
}

bool ScrollItemIntoView(lua_State* L, Noesis::FrameworkElement* list, Noesis::BaseComponent* item)
{
    RequireUI(L);
    // A TreeView or an expanded TreeViewItem owns its own children's containers,
    // so a nested journal entry is realized through its realized parent.
    if (!IsAvailable() || !list->mView || !IsA(list, "ItemsControl")) return false;
    Noesis::Ptr<Noesis::FrameworkElement> keepList(list);
    Noesis::Ptr<Noesis::BaseComponent> keepItem(item);
    // Same routine called by ListBox::ScrollIntoView: find the item in the
    // collection and let the virtualizing panel generate/scroll its container.
    using Bring = void(Noesis::FrameworkElement*, Noesis::BaseComponent*);
    reinterpret_cast<Bring*>(GetStaticSymbols().Noesis__ItemsControl__BringItemIntoView)(list, item);
    return true; // Lua resolves the generated controls again, possibly next tick.
}

bool SetSelected(Noesis::FrameworkElement* control)
{
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto prop = cls.Names.try_get(FixedString("IsSelected"));
    if (!prop || !prop->DepProperty || prop->DepProperty->IsReadOnly()) return false;
    bool selected = true;
    prop->DepProperty->GetValueManager()->SetValue(control, prop->DepProperty,
        &selected, 0, nullptr, nullptr, Noesis::Value::Destination_CurrentValue);
    return true;
}

void Hover(Noesis::FrameworkElement* control, char const* eventName)
{
    if (!control || !control->mView) return;
    auto const& cls = Noesis::gClassCache.GetClass(control->GetClassType());
    auto prop = cls.Names.try_get(FixedString(eventName));
    if (!prop || !prop->Event) return;
    using Construct = Noesis::MouseEventArgs*(Noesis::MouseEventArgs*, Noesis::BaseComponent*, Noesis::RoutedEvent const*);
    using Raise = void(Noesis::UIElement*, Noesis::RoutedEventArgs const&);
    // The game constructs the real event, including current pointer/button state.
    // MouseEventArgs has no destructor work and its verified ABI occupies 0x38 bytes.
#if !defined(__APPLE__)
    static_assert(sizeof(Noesis::MouseEventArgs) == 0x38);
#endif
    static_assert(std::is_trivially_destructible_v<Noesis::MouseEventArgs>);
    alignas(Noesis::MouseEventArgs) uint8_t storage[sizeof(Noesis::MouseEventArgs)]{};
    auto const& s = GetStaticSymbols();
    auto args = reinterpret_cast<Construct*>(s.Noesis__MouseEventArgs__Ctor)(
        reinterpret_cast<Noesis::MouseEventArgs*>(storage), control, prop->Event);
    reinterpret_cast<Raise*>(s.Noesis__UIElement__RaiseEvent)(control, *args);
}

bool FocusControl(lua_State* L, Noesis::FrameworkElement* control,
    std::optional<Noesis::FrameworkElement*> container,
    std::optional<Noesis::FrameworkElement*> hover,
    std::optional<Noesis::FrameworkElement*> previousHover)
{
    RequireUI(L);
    if (!IsAvailable() || !control->mView) return false;
    Noesis::Ptr<Noesis::FrameworkElement> keepControl(control);
    Noesis::Ptr<Noesis::FrameworkElement> keepContainer(container.value_or(nullptr));
    Noesis::Ptr<Noesis::FrameworkElement> keepHover(hover.value_or(control));
    Noesis::Ptr<Noesis::FrameworkElement> keepPrevious(previousHover.value_or(nullptr));
    auto const& s = GetStaticSymbols();
    using Bring = void(Noesis::FrameworkElement*);
    using Focus = bool(Noesis::UIElement*, bool);
    // Header items change tabs when selected; only list rows and journal tree
    // rows are supplied here. Their IsSelected binding moves the game's
    // selection as a click does. Resolve all objects again in Lua before each navigation.
    if (keepContainer && (IsA(keepContainer.GetPtr(), "ListBoxItem") || IsA(keepContainer.GetPtr(), "TreeViewItem"))
        && Enabled(L, keepContainer.GetPtr()))
        SetSelected(keepContainer.GetPtr());
    if (!control->mView) return false; // selection can rebuild the screen
    auto target = keepContainer ? keepContainer.GetPtr() : control;
    reinterpret_cast<Bring*>(s.Noesis__FrameworkElement__BringIntoView)(target);
    if (!control->mView) return false;
    // A text box is focused engaged, as a click focuses it: unengaged, it kept keyboard focus and
    // the typed text reached its view, yet none of it arrived (heard working engaged, 2026-12-11).
    bool focused = reinterpret_cast<Focus*>(s.Noesis__UIElement__Focus)(control, IsA(control, "TextBox"));
    if (!focused && keepContainer && keepContainer->mView)
        focused = reinterpret_cast<Focus*>(s.Noesis__UIElement__Focus)(keepContainer.GetPtr(), false);
    if (keepPrevious && keepPrevious.GetPtr() != keepHover.GetPtr()) Hover(keepPrevious.GetPtr(), "MouseLeave");
    if (keepHover && Enabled(L, keepHover.GetPtr())) Hover(keepHover.GetPtr(), "MouseEnter");
    return focused;
}

bool SelectTab(lua_State* L, Noesis::BaseComponent* owner, Noesis::FrameworkElement* item, STDString event)
{
    RequireUI(L);
    if (!item->mView || !Enabled(L, item)) return false;
    Noesis::Ptr<Noesis::BaseComponent> keepOwner(owner);
    Noesis::Ptr<Noesis::FrameworkElement> keepItem(item);
    Noesis::Ptr<Noesis::ICommand const> command(Command(ReadObject(owner, FixedString("CustomEvent"))));
    auto parameter = Noesis::Boxing::Box(event.c_str());
    if (!command || !command->CanExecute(parameter.GetPtr())) return false;
    // In BG3's controller XAML SelectionChanged does NOT open a tab. The
    // Prev/Next Click trigger selects an item, then invokes CustomEvent once.
    if (!SetSelected(item)) return false;
    command->Execute(parameter.GetPtr());
    return true;
}

// text: the graph also takes the keys that type a letter in the player's layout; PollInput then
// gives each as its fifth value.
// A view model's CustomEvent with the event's name, as an authored button with that
// CommandParameter runs it. Execute from Lua cannot: it takes an object, and a string is none
// (the pad's party line, "ShowInterrupts" for the portrait reached, refused 2026-12-23).
bool RunCustomEvent(lua_State* L, Noesis::BaseComponent* owner, STDString event)
{
    RequireUI(L);
    Noesis::Ptr<Noesis::BaseComponent> keepOwner(owner);
    Noesis::Ptr<Noesis::ICommand const> command(Command(ReadObject(owner, FixedString("CustomEvent"))));
    auto parameter = Noesis::Boxing::Box(event.c_str());
    if (!command || !command->CanExecute(parameter.GetPtr())) return false;
    command->Execute(parameter.GetPtr());
    return true;
}

bool SetInputContext(lua_State* L, STDString context, Array<SDLScanCode> keys,
    std::optional<Array<SDLScanCode>> ctrlKeys, std::optional<bool> text)
{
    RequireUpdate(L);
    auto toMask = [](Array<SDLScanCode> const& list) {
        bg3se::graph::Input::Keys mask{};
        for (auto key : list) {
            auto index = static_cast<unsigned>(key);
            if (index < mask.size()) mask[index] = true;
        }
        return mask;
    };
    return bg3se::graph::GetInput().Publish(std::string(context.c_str()), toMask(keys),
        ctrlKeys ? toMask(*ctrlKeys) : bg3se::graph::Input::Keys{}, text.value_or(false));
}

void ResetInput() { bg3se::graph::GetInput().Reset(); }
bool IsKeyboardMode() { return bg3se::graph::GetInput().KeyboardMode(); }
bool CanOwnInput() { return bg3se::graph::GetInput().Available(); }
// The game window has focus, on either device: a followed pad screen is read only then.
bool IsWindowFocused() { return bg3se::graph::GetInput().Focused(); }

UserReturn PollInput(lua_State* L)
{
    RequireUpdate(L);
    auto event = bg3se::graph::GetInput().Poll();
    if (!event) { lua::push(L, nullptr); return 1; }
    lua::push(L, STDString(event->Context.c_str()));
    lua::push(L, static_cast<SDLScanCode>(event->Key));
    lua::push(L, event->Shift);
    lua::push(L, event->Ctrl);
    // The typed letter as UTF-8, for a key taken for its letter; nil for a key owned by position.
    // SDL.cpp's TypedLetter gives one UTF-16 unit that is a letter, never half of a pair.
    if (event->Text == 0 || event->Text > 0xFFFF) { lua::push(L, nullptr); return 5; }
    auto unit = static_cast<wchar_t>(event->Text);
    lua::push(L, ToUTF8(WStringView(&unit, 1)));
    return 5;
}

// The extender hands a graph screen its typed letters (SetInputContext's text, PollInput's
// fifth value). A mod asks for this function before asking for letters.
bool CanTypeLetters() { return true; }

// Pad chords (PadInput.h): chord = button + (modifier + 1) * 32, SDL controller
// button numbers; a modifier part of 0 owns the bare button.
bool SetPadContext(lua_State* L, STDString context, Array<int> chords)
{
    RequireUpdate(L);
    bg3se::pad::Input::Bindings bindings{};
    for (auto chord : chords)
        if (chord >= 0 && chord < bg3se::pad::Input::Chords) bindings[chord] = true;
    return bg3se::pad::GetInput().Publish(std::string(context.c_str()), bindings);
}

void ResetPad() { bg3se::pad::GetInput().Reset(); }
bool CanOwnPad() { return bg3se::pad::GetInput().Available(); }
void SetPadEnabled(bool enabled) { bg3se::pad::GetInput().SetEnabled(enabled); }
bool IsPadEnabled() { return bg3se::pad::GetInput().Enabled(); }
// A press and release of an SDL controller button, given to the game as if pressed.
bool TapPad(int button) { return bg3se::pad::GetInput().Tap(button); }

UserReturn PollPad(lua_State* L)
{
    RequireUpdate(L);
    auto event = bg3se::pad::GetInput().Poll();
    if (!event) { lua::push(L, nullptr); return 1; }
    lua::push(L, STDString(event->Context.c_str()));
    lua::push(L, event->Chord);
    return 2;
}

void RegisterGraphLib()
{
    DECLARE_MODULE(Graph, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(GetRoot)
    MODULE_FUNCTION(Read)
    MODULE_FUNCTION(ReadAttached)
    MODULE_FUNCTION(Children)
    MODULE_FUNCTION(Parent)
    MODULE_FUNCTION(MouseOver)
    MODULE_FUNCTION(Activate)
    MODULE_FUNCTION(ClickControl)
    MODULE_FUNCTION(RunCommand)
    MODULE_FUNCTION(PressControl)
    MODULE_FUNCTION(OpenContextMenu)
    MODULE_FUNCTION(SetControlValue)
    MODULE_FUNCTION(ScrollItemIntoView)
    MODULE_FUNCTION(FocusControl)
    MODULE_FUNCTION(SelectTab)
    MODULE_FUNCTION(RunCustomEvent)
    MODULE_FUNCTION(IsAvailable)
    MODULE_FUNCTION(SetInputContext)
    MODULE_FUNCTION(ResetInput)
    MODULE_FUNCTION(IsKeyboardMode)
    MODULE_FUNCTION(CanOwnInput)
    MODULE_FUNCTION(IsWindowFocused)
    MODULE_FUNCTION(PollInput)
    MODULE_FUNCTION(CanTypeLetters)
    MODULE_FUNCTION(SetPadContext)
    MODULE_FUNCTION(ResetPad)
    MODULE_FUNCTION(CanOwnPad)
    MODULE_FUNCTION(SetPadEnabled)
    MODULE_FUNCTION(IsPadEnabled)
    MODULE_FUNCTION(TapPad)
    MODULE_FUNCTION(PollPad)
    END_MODULE()
}

END_NS()
