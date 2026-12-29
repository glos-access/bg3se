// The story engine on macOS: libOsiris.dylib exports its functions, its tables and the tables of virtual
// functions under their own names. Stands in for the Windows half of GameHooks/OsirisWrappers.cpp.
#include <stdafx.h>
#include <Extender/ScriptExtender.h>
#include <dlfcn.h>

namespace bg3se {

namespace {

void* Library{ nullptr };

void* Find(char const* name)
{
    auto address = Library ? dlsym(Library, name) : nullptr;
    if (!address) ERR("The story engine has no %s", name);
    return address;
}

// COsiStringTable::AddStr gives the handle back in a register; on Windows the caller passes a place for it.
using AddStringProc = OsiStringHandle (COsiStringTable** table, char const* text, bool isGuid);
AddStringProc* AddStr{ nullptr };
OsiStringHandle* AddString(COsiStringTable** table, OsiStringHandle& handle, char const* text, bool isGuid)
{
    handle = AddStr(table, text, isGuid);
    return &handle;
}

}

void OsirisWrappers::Initialize()
{
    Library = dlopen("@executable_path/../Frameworks/libOsiris.dylib", RTLD_NOW | RTLD_NOLOAD);
    if (!Library) Library = dlopen("@rpath/libOsiris.dylib", RTLD_NOW);
    if (!Library) {
        ERR("libOsiris.dylib is not loaded: %s", dlerror());
        return;
    }
    OsirisModule = (HMODULE)Library;

    // In the order in which COsiris::COsiris() makes them, as on Windows.
    Globals.StringTable = (COsiStringTable***)Find("OsiStringTable");
    Globals.Variables = (VariableDb**)Find("RuleVariableMan");
    Globals.Types = (OsiTypeDb**)Find("OsiDIVObjectTypesMan");
    Globals.Enums = (EnumDb**)Find("OsiParseSymtableMan");
    Globals.Functions = (FunctionDb**)Find("OsiFunctionMan");
    Globals.Objects = (ObjectDb**)Find("OsiDIVObjectsMan");
    Globals.Goals = (GoalDb**)Find("OsiGoalMan");
    Globals.Adapters = (AdapterDb**)Find("ReteAdaptorFactory");
    Globals.Databases = (DatabaseDb**)Find("ReteDBaseFactory");
    Globals.Nodes = (NodeDb**)Find("ReteNodeFactory");
    Globals.DebugFlags = (DebugFlag*)Find("ParserFlags");

    Globals.GetString = (COsiStringTableGetStringProc*)Find("_ZN15COsiStringTable6GetStrE16COsiStringHandle");
    AddStr = (AddStringProc*)Find("_ZN15COsiStringTable6AddStrEPKcb");
    if (AddStr) Globals.AddString = &AddString;
    Globals.AddStringRef = (COsiStringTableAddStringRefProc*)Find("_ZN15COsiStringTable9AddStrRefE16COsiStringHandle");
    Globals.RemoveString = (COsiStringTableRemoveStringProc*)Find("_ZN15COsiStringTable9RemoveStrE16COsiStringHandle");

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
#define WRAP(function, name) if (auto address = Find(name)) function.Wrap(address)
    WRAP(RegisterDivFunctions, "_ZN7COsiris20RegisterDIVFunctionsEP19TOsirisInitFunction");
    WRAP(InitGame, "_ZN7COsiris8InitGameEv");
    WRAP(DeleteAllData, "_ZN7COsiris13DeleteAllDataEb");
    WRAP(GetFunctionMappings, "_ZN7COsiris19GetFunctionMappingsEPP11MappingInfoPj");
    WRAP(OpenLogFile, "_ZN7COsiris11OpenLogFileEPKwj");
    WRAP(CloseLogFile, "_ZN7COsiris12CloseLogFileEv");
    WRAP(Load, "_ZN7COsiris4LoadER12COsiSmartBuf");
    WRAP(Compile, "_ZN7COsiris7CompileEPKwS1_");
    WRAP(Merge, "_ZN7COsiris5MergeEPKw");
    WRAP(Event, "_ZN7COsiris5EventEjP16COsiArgumentDesc");
#undef WRAP
    Call.Wrap(&CallWrapper);
    Query.Wrap(&QueryWrapper);
    Error.Wrap(&ErrorWrapper);
    // RuleActionCall serves the story debugger, which is off here.
    DetourTransactionCommit();
}

void OsirisWrappers::Shutdown()
{
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    RegisterDivFunctions.Unwrap();
    InitGame.Unwrap();
    DeleteAllData.Unwrap();
    GetFunctionMappings.Unwrap();
    OpenLogFile.Unwrap();
    CloseLogFile.Unwrap();
    Load.Unwrap();
    Compile.Unwrap();
    Merge.Unwrap();
    Event.Unwrap();
    Call.Unwrap();
    Query.Unwrap();
    Error.Unwrap();
    DetourTransactionCommit();
}

// Every class of node by the name of its table; behind the first two entries, which the compiler keeps
// for itself, the functions begin.
bool OsirisWrappers::ResolveNodeVMTsInternal()
{
    struct { NodeType Type; char const* Table; } const tables[] = {
        { NodeType::Database, "_ZTV9CReteFact" },
        { NodeType::Proc, "_ZTV10CReteEvent" },
        { NodeType::DivQuery, "_ZTV13CReteDIVQuery" },
        { NodeType::And, "_ZTV8CReteAnd" },
        { NodeType::NotAnd, "_ZTV9CReteNAnd" },
        { NodeType::RelOp, "_ZTV17CReteRelCondition" },
        { NodeType::Rule, "_ZTV19CReteRuleActionPart" },
        { NodeType::InternalQuery, "_ZTV18CReteInternalQuery" },
        { NodeType::UserQuery, "_ZTV13CReteOsiQuery" }
    };
    for (auto const& entry : tables) {
        auto table = (void**)Find(entry.Table);
        if (!table) return false;
        SaveNodeVMT(entry.Type, (NodeVMT*)(table + 2));
    }
    return true;
}

}
