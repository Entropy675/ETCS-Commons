#ifndef NETWORKPROVIDER_PROPOSAL_H__
#define NETWORKPROVIDER_PROPOSAL_H__
#include "../../../ontology.h"
#include "Bodies.h"
#include "Edge.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace etcs_link
{

/*
 * A SCRIPT ON A STREAM: its lines, one to a frame, after a first frame that
 * says how many ("#12"). Whoever takes it knows it whole from cut short, and
 * takes nothing of one that was cut.
 */
template <typename Stream>
inline bool write_script(Stream& to, const std::vector<std::string>& lines)
{
    ETCS::Buffer head;
    head.writeString(("#" + std::to_string(lines.size())).c_str());
    if (!to.writeRaw(head)) return false;
    for (const std::string& line : lines)
    {
        ETCS::Buffer b;
        b.writeString(line.c_str());
        if (!to.writeRaw(b)) return false;
    }
    return true;
}

} // namespace etcs_link

/*
 * Proposal -- an ETCS script that somebody would like run, and whether the
 * host has accepted it.
 *
 * Written where it is thought of, a line at a time, and sent to a Room there
 * is a surface of (Remote.h). The sending line waits until the host decides:
 *
 *     spawn NetworkProvider::Proposal mine
 *     mine.Add(requires kart)
 *     mine.Add(kart.SetColour(3))
 *     mine.Script(red) -> room.Propose()
 *     room.Standing(red)                       accepted, waiting or none
 *
 * There it is a child of the Room: whose it is, what they call it, its lines,
 * and whether it is accepted. A page or a menu shows those and calls Open or
 * Delete, and keeps nothing of its own.
 *
 * [Gate]: closed as it arrives, and `Script` gives nothing until the host
 * opens it. Open is to accept, Delete is to reject. Neither can be asked over
 * a link, whatever is published. One written in this runtime is open from the
 * start, since it is this runtime that runs it.
 *
 * WHAT IS ACCEPTED IS WHAT RUNS. Its lines do not change once it has arrived,
 * and `run` and `detach` are refused in it, since they name a script that is
 * not in it.
 *
 * It runs nothing by itself. The host streams `Script` into the Shell that is
 * to run it (Shell.RunLines), and what that shell was bound is what its
 * `requires` can name.
 */
class Proposal : public GateBase<Proposal>, public LifecycleBase<Proposal>
{
public:
    WIRE_TYPE_IDENTITY(Proposal);

    static constexpr size_t kLine = 250;          // a line, so that it fits a frame marked as shown too
    static constexpr size_t kText = 64 * 1024;    // all of them

    Proposal() = default;
    // One that arrived in a Room, by that link or, with none, from here.
    // `decided` is what whoever sent it waits on.
    Proposal(std::string name, std::vector<std::string> lines, std::shared_ptr<etcs_link::Edge> via,
             std::shared_ptr<etcs_link::Bell> decided)
        : name_(std::move(name)), by_(via ? via->farName() : std::string()), lines_(std::move(lines)),
          via_(via), arrived_(true), open_(!via), decided_(std::move(decided)) {}

    const std::string& Name() const { return name_; }
    const std::string& By() const   { return by_; }       // the guest's name, or nothing for this runtime's own
    bool Of(etcs_link::Edge* asks) const { return asks ? via_.lock().get() == asks : by_.empty(); }
    std::vector<std::string> Lines() const { std::lock_guard<std::mutex> lock(mu_); return lines_; }

    bool Add(const std::string& line, std::string& why)
    {
        if (arrived_) { why = "it has been sent, and stays as it is"; return false; }
        std::lock_guard<std::mutex> lock(mu_);
        return add(lines_, bytes_, line, why);
    }
    // What a terminal would act on, or a second line within one, is not what
    // the host would see it to be.
    static bool plain(const std::string& s)
    {
        for (const unsigned char c : s) if ((c < 0x20 && c != '\t') || c == 0x7f) return false;
        return true;
    }
    // One more line of a script, if a proposal may hold it.
    static bool add(std::vector<std::string>& lines, size_t& bytes, const std::string& line, std::string& why)
    {
        const size_t s = line.find_first_not_of(" \t\r");
        if (s == std::string::npos) return true;
        if (!plain(line))                { why = "a line holds a control character"; return false; }
        if (line.size() > kLine)         { why = "a line is longer than " + std::to_string(kLine) + " bytes"; return false; }
        if (bytes + line.size() > kText) { why = "it is longer than " + std::to_string(kText) + " bytes"; return false; }
        if (line[s] != '#')
        {
            const ETCS::Command cmd = ETCS::parse_line(line);
            if (const auto* e = std::get_if<ETCS::CmdError>(&cmd)) { why = "'" + line + "': " + e->message; return false; }
            if (std::holds_alternative<ETCS::CmdRun>(cmd) || std::holds_alternative<ETCS::CmdDetach>(cmd))
            { why = "'" + line + "' runs a script that is not in it"; return false; }
        }
        bytes += line.size();
        lines.push_back(line);
        return true;
    }

    bool OpenConcrete(const ETCS::Buffer&) override
    {
        if (etcs_link::Edge::caller()) return false;
        if (open_.exchange(true)) return true;
        addTag(ETCS::Buffer("accepted"));
        if (decided_) decided_->ring();
        return true;
    }
    // Takes the acceptance back. What has run has run.
    bool CloseConcrete() override
    {
        if (etcs_link::Edge::caller()) return false;
        if (open_.exchange(false)) removeTag(ETCS::Buffer("accepted"));
        return true;
    }
    bool IsOpenConcrete() const override { return open_.load(); }

    void ReleaseConcrete() { if (decided_) decided_->stop(); }
    bool DeleteConcrete() override
    {
        if (etcs_link::Edge::caller()) return false;
        return ETCS::DestroyEvent{ "NetworkProvider:Proposal", this }();
    }

private:
    std::string                      name_, by_;
    mutable std::mutex               mu_;
    std::vector<std::string>         lines_;
    size_t                           bytes_ = 0;
    std::weak_ptr<etcs_link::Edge>   via_;
    bool                             arrived_ = false;
    std::atomic<bool>                open_{ true };
    std::shared_ptr<etcs_link::Bell> decided_;
};

#endif // NETWORKPROVIDER_PROPOSAL_H__
