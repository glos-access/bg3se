#include <stdafx.h>
#include <Extender/Shared/Hooks.h>
#include <Extender/ScriptExtender.h>
#include <Extender/Shared/ExtensionState.h>
#include <GameDefinitions/Net.h>
#include <GameDefinitions/Stats/Cache.h>

BEGIN_SE()


void Hooks::Startup()
{
    if (loaded_) {
        return;
    }

    auto& lib = gExtender->GetEngineHooks();
    lib.RPGStats__ParseDataBuffers.SetPreHook(&Hooks::OnParseDataBuffers, this);
    eocnet__ClientConnectMessage__Serialize.SetWrapper(&Hooks::OnClientConnectMessage, this);
    
    loaded_ = true;
}

void Hooks::HookNetworkMessages(net::MessageFactory* factory)
{
    if (networkingInitialized_) {
        return;
    }

    if (factory->MessagePools.size() <= (unsigned)NetMessage::NETMSG_CLIENT_CONNECT) {
        ERR("MessageFactory not initialized yet");
        return;
    }

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());

    auto clientConnect = factory->MessagePools[(unsigned)NetMessage::NETMSG_CLIENT_CONNECT]->Template;
    eocnet__ClientConnectMessage__Serialize.Wrap((*(net::Message::VMT**)clientConnect)->Serialize);

    DetourTransactionCommit();

    networkingInitialized_ = true;
}

#if defined(__APPLE__)
void Hooks::OnParseDataBuffers(void*, stats::RPGStats* self, void*)
{
    // Every file is read by then; the first one to be parsed is the moment Windows has a function of its own for.
    if (!gExtender->GetStatLoadOrderHelper().IsLoading()) return;

#else
void Hooks::OnParseDataBuffers(stats::RPGStats* self)
{
#endif
    stats::gStatStructureCache.Invalidate();

    gExtender->GetCurrentExtensionState()->OnStatsStructureLoaded();

    gExtender->GetStatLoadOrderHelper().OnLoadFinished();
}

void Hooks::OnClientConnectMessage(net::Message::SerializeProc* wrapped, net::Message* msg, net::BitstreamSerializer* serializer)
{
    auto m = (net::ClientConnectMessage*)msg;
    if (serializer->IsWriting) {
        gExtender->GetClient().GetNetworkManager().OnClientConnectMessage(m);
    }

    wrapped(msg, serializer);
}

END_SE()
