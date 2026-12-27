#ifndef NETWORKPROVIDER_KERNELWITNESS_H__
#define NETWORKPROVIDER_KERNELWITNESS_H__
#include "../../../ontology.h"

#include <atomic>
#include <cstdint>

/*
 * KernelWitness -- an authority a Wrapper can be on ONE machine: what it
 * guards is reached only by a process of the user it names, on the kernel's
 * word for it.
 *
 * It judges at each opening, not at each frame: a bind, a call and a stream
 * are each put to it (Gate's Accepts) with the far side's "<uid> <pid>" as
 * the kernel gives it for a socket file (Edge.h, Credentials). Over a network
 * the kernel says nothing, so what this guards is not reached from one at
 * all.
 *
 * The surface carries one too, as for any wrapper (ontology/Remote.h).
 *
 * [Gate]: Open(<uid>) names the user, and it takes nobody until then.
 */
class KernelWitness : public WrapperBase<KernelWitness>, public LifecycleBase<KernelWitness>
{
public:
    WIRE_TYPE_IDENTITY(KernelWitness);

    bool OpenConcrete(const ETCS::Buffer& config)
    {
        ETCS::Buffer in  = config;
        int64_t      uid = -1;
        in >> uid;
        if (uid < 0 || uid > UINT32_MAX) return false;
        uid_.store(uid);
        return true;
    }
    bool CloseConcrete()        { uid_.store(-1); return true; }
    bool IsOpenConcrete() const { return uid_.load() >= 0; }

    bool AcceptsConcrete(ETCS::Buffer& who) const
    {
        ETCS::Buffer in  = who;
        int64_t      uid = -1;
        if (in.written) in >> uid;
        return uid >= 0 && uid == uid_.load();
    }

    bool WrapConcrete(ETCS::MBuffer&, ETCS::SignalContext)   { return true; }
    bool UnwrapConcrete(ETCS::MBuffer&, ETCS::SignalContext) { return true; }
    void CloseConcrete(ETCS::MBuffer&, ETCS::SignalContext)  {}
    ETCS::WireScope ScopeConcrete() const { return ETCS::WireScope::Socket; }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "NetworkProvider:KernelWitness", this }(); }

private:
    std::atomic<int64_t> uid_{ -1 };
};

#endif // NETWORKPROVIDER_KERNELWITNESS_H__
