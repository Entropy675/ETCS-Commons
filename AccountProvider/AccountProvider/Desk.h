#ifndef ACCOUNTPROVIDER_DESK_H__
#define ACCOUNTPROVIDER_DESK_H__
#include "Accounts.h"

#include <atomic>
#include <string>

/*
 * Desk -- where a guest asks. It hands each request to the Accounts it stands
 * under and gives back what they say.
 *
 * IT HAS NO VERB OF THE HOST'S, so a name too many in a Room's Publish cannot
 * reach one. Each request proves itself (Keys.h), so who sent it is not asked.
 *
 * [Gate]: open from the start; shut, it refuses everyone.
 *
 * On the person's side it is a surface of the host's (ontology/Remote.h), and a
 * Member asks it in the same way.
 */
class Desk : public GateBase<Desk>, public LifecycleBase<Desk>
{
public:
    WIRE_TYPE_IDENTITY(Desk);

    bool OpenConcrete(const ETCS::Buffer&) { open_ = true; return true; }
    bool CloseConcrete()                   { open_ = false; return true; }
    bool IsOpenConcrete() const            { return open_; }

    void Ask(const char* verb, ETCS::Buffer& io)
    {
        Accounts* all = open_ ? etcs_account::above<Accounts>(this) : nullptr;
        const std::string said = all ? all->Ask(verb, io) : std::string("refused");
        io.reset();
        io.writeString(said.c_str());
    }

    bool DeleteConcrete() override { return ETCS::DestroyEvent{ "AccountProvider:Desk", this }(); }

private:
    std::atomic<bool> open_{ true };
};

#endif // ACCOUNTPROVIDER_DESK_H__
