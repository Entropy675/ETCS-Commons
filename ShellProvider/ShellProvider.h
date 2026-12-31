#ifndef SHELLPROVIDER_H__
#define SHELLPROVIDER_H__

#define ETCS_DLL_EXPORTS

/*
 * THIS MODULE HOSTS THE EXECUTOR.
 *
 * Declared before core_defs.h so CommandExecutor.h sees it: a Shell runs
 * scripts, so the engine has to be compiled where the Shell lives. See the
 * ETCS_EXECUTOR_HOST banner in core/CommandExecutor.h for why this is opt-in
 * per module rather than open to all of them.
 */
#define ETCS_SHELL_HOST 1

#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_ShellProvider.h"
#include "NextRuntime.h"

/*
 * ShellProvider -- a Shell, and what a person types at one that is not a line.
 *
 *   Shell  -- the type you hand ETCS scripts to
 *             [Gate + Lifecycle]. One class, Shell.h; the
 *             platform fork is the Terminal, not the Shell -- the contract
 *             name says the role, not the terminal API (Shell.h).
 *   SecretPrompt -- a secret typed at the terminal and held Private
 *             [Private + Lifecycle] (SecretPrompt.h).
 *
 * The Shell's surface is small because a shell is not a program: give it a script.
 * Everything expressive is in WHAT you run, not in how many verbs the shell
 * has.
 *
 * SHELL IS OPTIONAL, AND THAT FALLS OUT RATHER THAN BEING ENFORCED. A loader
 * with no modules boots and wires entities in C++ exactly as before; running an
 * .etcs script is what needs one of these. Nothing in core asks whether a Shell
 * exists, so its absence costs nothing.
 */

#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

// An input's bytes, as a script line carries them.
inline std::string shell_to_hex(const ETCS::Buffer& b)
{
    static const char digit[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < b.written; ++i)
    {
        const unsigned char c = static_cast<unsigned char>(b.buf[i]);
        out += digit[c >> 4];
        out += digit[c & 15];
    }
    return out;
}
inline bool shell_from_hex(const std::string& hex, ETCS::Buffer& out)
{
    if (hex.empty() || hex.size() % 2) return false;
    auto of = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    std::string raw;
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        const int hi = of(hex[i]), lo = of(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        raw += static_cast<char>(hi << 4 | lo);
    }
    out.clear();
    out.writeRaw(raw.data(), raw.size());
    return out.written == raw.size();
}
inline std::vector<ETCS::EnteredInput> shell_entered(uint64_t rid)
{
    ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
    return held ? etcs_entered_in_tree(held.get()) : std::vector<ETCS::EnteredInput>();
}
inline std::string shell_type_of(ETCS::Entity* e)
{ return e->getSourceModule().toString() + ":" + e->getSourceTag().toString(); }

// Which value of a Record this is, and what is in it, for telling whether the
// Record before it said the same bytes. Two hashes: one alone would now and
// then call two different layers the same.
struct ShellSaid
{
    uint64_t a = 0, b = 0;
    size_t   size = 0;
    explicit ShellSaid(const std::vector<char>& v)
        : a(XXH64(v.data(), v.size(), 1)), b(XXH64(v.data(), v.size(), 2)), size(v.size()) {}
    bool operator<(const ShellSaid& o) const { return std::tie(a, b, size) < std::tie(o.a, o.b, o.size); }
};

// How many inputs entered that tree.
inline uint64_t shell_places(uint64_t rid)
{
    ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
    Environmental_* v = held ? etcs_environmental_of(held.get()) : nullptr;
    if (!v) return 0;
    std::lock_guard<std::recursive_mutex> lk(v->TreeOrder().mu);
    return v->TreeOrder().places;
}

// What is in that tree now (ontology/Record.h).
inline bool shell_stands(uint64_t rid, ETCS::EnvironmentState& st)
{
    ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
    Record_* r = held ? etcs_record_of(held.get()) : nullptr;
    if (r) r->Snapshot(st);
    return r != nullptr;
}

// The same, as four numbers that two runtimes can compare.
struct ShellStands
{
    uint64_t place = 0, chain = 0, state_hash = 0, data_hash = 0;
    ShellStands() = default;
    explicit ShellStands(const ETCS::EnvironmentState& st)
        : place(st.seq), chain(st.chain), state_hash(st.state_hash), data_hash(st.data_hash) {}
    bool operator==(const ShellStands& o) const
    { return place == o.place && chain == o.chain && state_hash == o.state_hash && data_hash == o.data_hash; }
};

// How a run begins: which it is, and every script this process was started with.
template <typename Stream>
inline bool shell_say_start(Stream& stream, ETCS::Entity* top, const Shell::KeptRun& was, const std::string& when)
{
    ETCS::RunWords start;
    start << was.run << was.places << uint64_t(was.own) << top->getRID() << shell_type_of(top) << when;
    bool ok = etcs_run_say(stream, ETCS::RunSays::Start, start, true);
    const auto& scripts = ETCS::getLoader().start_scripts;
    for (size_t i = 0; ok && i < scripts.size(); ++i)
    {
        ETCS::RunWords w;
        w << scripts[i].path << scripts[i].body;
        ok = etcs_run_say(stream, ETCS::RunSays::Script, w, true);
    }
    return ok;
}

// One input, and `chain` over the ones said so far with it.
template <typename Stream>
inline bool shell_say_input(Stream& stream, const ETCS::EnteredInput& one, uint64_t& chain, bool more)
{
    ETCS::RunWords w;
    chain = ETCS::etcs_entered_link(chain, one.local, one.input, one.action);
    w << one.place << one.local << one.input << one.loose.hash << one.loose.store
      << (one.loose.bytes ? *one.loose.bytes : std::vector<char>()) << one.let_go << chain << one.action;
    return etcs_run_say(stream, ETCS::RunSays::Input, w, more);
}

// A Record of `st` on the stream: its hashes and, when it is whole, its values.
// What the one before it held already is named and not sent again.
template <typename Stream>
inline bool shell_say_record(Stream& stream, const ETCS::EnvironmentState& st, std::map<ShellSaid, uint64_t>& before)
{
    const uint64_t n = st.whole() ? st.values.size() : 0;
    const ETCS::RunRecord head{ st.seq, st.chain, st.state_hash, st.data_hash, st.whole(), n };
    if (!etcs_run_say(stream, ETCS::RunSays::Record, head.said(), n > 0)) return false;
    std::map<ShellSaid, uint64_t> now;
    for (uint64_t i = 0; i < n; ++i)
    {
        const ETCS::EnvironmentValue& v = st.values[i];
        uint64_t tag_hash = 0;
        for (const auto& t : st.types) if (t.type == v.type) tag_hash = t.tag_hash;
        const ShellSaid said(v.value);
        const auto      had = before.find(said);
        ETCS::RunWords  w;
        w << v.rid << v.type << tag_hash << v.name;
        // A short one costs less said again than named.
        const bool again = had != before.end() && v.value.size() > sizeof(uint64_t);
        if (again) w << had->second; else w << v.value;
        w << std::string();
        if (!etcs_run_say(stream, again ? ETCS::RunSays::Again : ETCS::RunSays::Value, w, i + 1 < n)) return false;
        now.emplace(said, i);
    }
    if (n) before.swap(now);
    return true;
}

// ── Shell ────────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC(Shell, Create)
{
    (void)ctx; (void)data;
    self.Establish();
    ETCS_LOG("Shell::Create", "RID:" << self.getRID() << " ready.");
}

/*
 * Run <path> -- execute a script to completion, on this thread.
 *
 * Blocking on purpose. `run` in the language already means "launch and wait"
 * (Command.h's grammar note), and a shell asked to run a script is the same
 * statement one level up. The non-blocking form is Detach, below, which is a
 * different verb because it is a different causal claim.
 */
DEFINE_WORK_FUNC_TYPED(Shell, Run, (std::string, path))
{
    (void)ctx;
    if (!self.RunScript(path))
        ETCS_LOG("Shell::Run", "'" << path << "' did not complete.");
}

/*
 * <a>.<Script>(...) -> sh.RunLines() -- run the script that stream carries, on
 * this thread, once the whole of it has come.
 *
 * Its first frame is "#<n>", and n lines follow, one to a frame. One that stops
 * short of its count runs nothing: half a script is not the one that was sent.
 * What it may name is what this shell was bound (Shell::RunText).
 */
DEFINE_STREAM_FUNC_CONSUME(Shell, RunLines, ScriptLines)
{
    (void)data; (void)ctx;
    std::string  text;
    ETCS::Buffer b;
    if (!stream.readRaw(b)) { ETCS_LOG("Shell::RunLines", "nothing came to run."); return; }
    const size_t said = std::strtoul(b.toString().c_str() + (b.written ? 1 : 0), nullptr, 10);
    size_t got = 0;
    for (; got < said && stream.readRaw(b); ++got) text += b.toString() + "\n";
    if (got < said) { ETCS_LOG("Shell::RunLines", got << " of " << said << " lines came -- not run."); return; }
    if (!self.RunText(text)) ETCS_LOG("Shell::RunLines", "the script did not complete.");
}

/*
 * Detach <path> -- make a CHILD shell named for a script, carrying a copy of
 * this shell's bindings.
 *
 * It starts nothing (Shell::Detach). Running a script alongside is the
 * language's own `detach`, which the executor carries from start to join.
 *
 * Logs the child's RID because that RID is the handle to it.
 */
DEFINE_WORK_FUNC_TYPED(Shell, Detach, (std::string, path))
{
    (void)ctx;
    const uint64_t child = self.Detach(ETCS::Buffer(path.c_str()));
    if (!child) { ETCS_LOG("Shell::Detach", "refused '" << path << "'."); return; }
    ETCS_LOG("Shell::Detach", "'" << path << "' is child RID:" << child << ".");
}

/*
 * Bind <name> <data> -- put a value in this shell's bindings.
 *
 * The bindings travel to every child this shell makes, by value: a reference
 * into the scope that bound one is dead by the time a child looks.
 *
 * Refuses rather than truncating when the value will not fit -- a silently
 * shortened value is a script that half-works with nothing to say why.
 */
DEFINE_WORK_FUNC_TYPED(Shell, Bind, (std::string, name), (std::string, value))
{
    (void)ctx;
    if (!self.Bind(ETCS::Buffer(name.c_str()), value.c_str(), value.size()))
        ETCS_LOG("Shell::Bind", "'" << name << "' rejected -- value does not fit "
                 "the standard buffer (" << ETCS::Buffer::bufsize << " bytes).");
}

// Stop accepting work: the shell's skin closes, one way (Shell::Halt). The
// latch is the whole request, and whatever is running notices at its next
// opportunity.
DEFINE_WORK_FUNC(Shell, Halt)
{
    (void)ctx; (void)data;
    ETCS_LOG("Shell::Halt", "RID:" << self.getRID()
             << (self.Halt() ? " halting." : " was already halting."));
}

/*
 * Spawn <Provider::Tag> -- create a type from any module, through the loader.
 *
 * The gap this closes: a module could always create its OWN types (addTag<T>
 * compiles the type in) and the loader could create anyone's, but no module
 * could ask for another module's. Nothing was stopping it -- LoadEvent is
 * present in module builds and the ordering thread is the one that acts on it;
 * it simply had no caller.
 */
DEFINE_WORK_FUNC_TYPED(Shell, Spawn, (std::string, origin_tag))
{
    (void)ctx;
    const uint64_t rid = self.SpawnForeign(origin_tag);
    if (!rid) { ETCS_LOG("Shell::Spawn", "'" << origin_tag << "' produced nothing."); return; }
    ETCS_LOG("Shell::Spawn", "'" << origin_tag << "' -> RID:" << rid << ".");
}

// ── what entered a tree (ontology/Environmental.h) ────────────────────────

// No hold on the entity meanwhile: taking an input may make or delete others,
// which waits on the thread that a delete waiting on the hold would keep.
inline bool shell_enter(uint64_t rid, const ETCS::Buffer& input, const ETCS::Content& beside = ETCS::Content())
{
    Environmental_* v = etcs_environmental_of(ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid));
    return v && v->Enter(input, beside);
}

// An input as it came, from what was kept of it and what lay beside
// (Environmental_::Whole).
inline bool shell_whole(uint64_t rid, const ETCS::Buffer& kept, const ETCS::Content& loose, ETCS::Buffer& whole)
{
    Environmental_* v = etcs_environmental_of(ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), rid));
    return v && v->Whole(kept, loose, whole);
}

// Who stands at a local RID of a tree. Gone through again when it is asked for
// one it hasn't seen: a member that comes later has a later one.
class ShellMembers
{
public:
    explicit ShellMembers(uint64_t top) : m_top(top) {}
    uint64_t operator[](uint64_t local)
    {
        auto it = m_at.find(local);
        if (it == m_at.end())
        {
            m_at.clear();
            ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), m_top);
            if (held) etcs_local_members(held.get(), m_at);
            it = m_at.find(local);
        }
        return it == m_at.end() ? 0 : static_cast<uint64_t>(it->second);
    }
    // Among those seen so far, for a number that may be none.
    uint64_t known(uint64_t local) const
    {
        const auto it = m_at.find(local);
        return it == m_at.end() ? 0 : static_cast<uint64_t>(it->second);
    }
private:
    uint64_t                        m_top;
    std::map<ETCS::RID, ETCS::RID>  m_at;
};

// One that is a call: called again, as from outside, on the member at `local`.
inline bool shell_call(ShellMembers& members, uint64_t local, const ETCS::Buffer& action, const ETCS::Buffer& kept, const ETCS::SignalContext& ctx)
{
    ETCS::Buffer argument = ETCS::etcs_renumbered(kept, [&members](ETCS::RID at) -> ETCS::RID
    { return at > UINT32_MAX ? members[at] : members.known(at); });
    ETCS::Entity* e = ETCS::etcs_resolve_rid_anywhere(&ETCS::getLoader(), members[local]);
    if (!e) return false;
    try { ETCS::Entity::callFromOutside(e, action, argument, ctx); }
    catch (const std::exception& x) { ETCS_LOG("Shell::Enter", action.c_str() << " failed: " << x.what()); return false; }
    return true;
}

// Enter <rid> <local> <hex> [<action>] -- hand one input to the member that stands
// at <local> in that entity's tree, the way it came in the first time. This is the
// line a replay is made of. With an action it is a call, and <hex> its argument,
// or - for none.
DEFINE_WORK_FUNC_TYPED(Shell, Enter, (uint64_t, rid), (uint64_t, local), (std::string, hex), (std::string, action))
{
    (void)self;
    ETCS::Buffer input;
    if (hex != "-" && !shell_from_hex(hex, input)) { ETCS_LOG("Shell::Enter", "'" << hex << "' is not an input."); return; }
    ShellMembers members(rid);
    if (action.empty() ? !shell_enter(members[local], input) : !shell_call(members, local, ETCS::Buffer(action.c_str()), input, ctx))
        ETCS_LOG("Shell::Enter", "RID:" << rid << ": nobody at " << local << " took it.");
}

// Entered <rid> -- how much entered that entity's tree, and the chain over it
// all in the tree's order. A replay that went right prints the same line.
DEFINE_WORK_FUNC_TYPED(Shell, Entered, (uint64_t, rid))
{
    (void)self; (void)ctx;
    ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
    Environmental_* v = held ? etcs_environmental_of(held.get()) : nullptr;
    if (!v) { ETCS_LOG("Shell::Entered", "RID:" << rid << " takes no inputs."); return; }
    ETCS::EnteredOrder& order = v->TreeOrder();
    std::lock_guard<std::recursive_mutex> lk(order.mu);
    ETCS_LOG("Shell::Entered", order.places << " inputs, chain " << order.chain);
}

// Hashes <rid> -- the two hashes of that entity and everything under it: what
// there is, and the values behind it (ontology/Record.h).
DEFINE_WORK_FUNC_TYPED(Shell, Hashes, (uint64_t, rid))
{
    (void)self; (void)ctx;
    ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
    Record_* r = held ? etcs_record_of(held.get()) : nullptr;
    if (!r) { ETCS_LOG("Shell::Hashes", "RID:" << rid << " states no values."); return; }
    ETCS::EnvironmentState st;
    r->Snapshot(st);
    ETCS_LOG("Shell::Hashes", "at input " << st.seq << ": state " << st.state_hash << ", data " << st.data_hash
             << ", " << st.values.size() << " values" << (st.whole() ? ", whole" : ", not whole"));
    for (const auto& g : st.gaps)
        ETCS_LOG("Shell::Hashes", "  not in it: " << g.type.c_str() << " RID:" << g.rid
                 << (g.reaches ? " changes RID:" + std::to_string(g.reaches) + ", which is not under it"
                               : std::string(" states no values")));
}

/*
 * EnteredScript(<rid>, <name>) -- what entered that entity's tree, as the lines
 * that say it again: a script that needs a Shell called <name>, to be run after
 * the start script that makes the tree, in a runtime where nothing entered yet.
 *
 * RunLines' frames: "#<n>", then n lines.
 */
DEFINE_STREAM_FUNC_PRODUCE(Shell, EnteredScript, ScriptLines)
{
    (void)self;
    uint64_t    rid = 0;
    std::string name;
    data >> rid >> name;
    const std::vector<ETCS::EnteredInput> all = shell_entered(rid);
    auto say = [&](const std::string& line)
    {
        ETCS::Buffer b;
        b.writeString(line.c_str());
        return line.size() < ETCS::Buffer::bufsize && stream.writeRaw(b);
    };
    bool ok = say("#" + std::to_string(all.size() + 1)) && say("requires " + name + " [Shell]");
    for (size_t i = 0; ok && i < all.size() && !ctx.isInterrupted() && !ctx.isTerminated(); ++i)
    {
        const std::string at = name + ".Enter(" + std::to_string(rid) + ", " + std::to_string(all[i].local) + ", ";
        ETCS::Buffer      whole;
        if (all[i].action.written)
            ok = say(at + (all[i].input.written ? shell_to_hex(all[i].input) : "-") + ", " + all[i].action.toString() + ")");
        else
            ok = shell_whole(all[i].rid, all[i].input, all[i].loose, whole) && say(at + shell_to_hex(whole) + ")");
    }
    if (!ok) ETCS_LOG("Shell::EnteredScript", "stopped short: a line did not go out whole.");
    if (stream.isOpen()) stream.closeWrite();
}

/*
 * Record(<rid>, <every>) -> <store>.Keep() -- say what enters that entity's
 * tree, each input as it lands, and a Record of the tree after every <every> of
 * them (none when it is 0). ontology/RecordStream.h is the shape.
 *
 * Asleep between inputs: taking one is a crossing, and that is what wakes it.
 * It ends with the script it is in, with the entity, or when nobody reads it.
 *
 * A run this shell has put back (Resume) is gone on with; otherwise it is a new
 * one.
 */
DEFINE_STREAM_FUNC_PRODUCE(Shell, Record, Run)
{
    uint64_t rid = 0, every = 0;
    data >> rid >> every;
    // Told to stop from above, it still says what came in until then, and Keep
    // reads that. Its own raise ends a write that waits, as anywhere.
    ETCS::SignalContext own = ctx;
    own.up = own.provider = nullptr;
    stream.bindContext(own);
    const Shell::KeptRun was = self.ResumedAt(rid);
    uint64_t next = was.places, chain = was.chain, recorded = was.recorded;
    std::map<ShellSaid, uint64_t> before;
    bool ok = true, begun = false, noted = false;
    while (ok)
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        const bool     over = ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen();
        std::vector<ETCS::EnteredInput> all;
        ETCS::EnvironmentState    st;
        bool                      due = false;
        {
            ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
            Environmental_* v = held ? etcs_environmental_of(held.get()) : nullptr;
            if (!v)
            {
                if (!begun) ETCS_LOG("Shell::Record", "RID:" << rid << " takes no inputs: nothing to keep.");
                break;
            }
            if (!begun)
            {
                ok = shell_say_start(stream, held.get(), was, std::string());
                begun = true;
            }
            // What enters while a group is being stored is the next group, so
            // a slow store takes fewer and larger ones.
            uint64_t places = 0;
            {
                ETCS::EnteredOrder& order = v->TreeOrder();
                std::lock_guard<std::recursive_mutex> lk(order.mu);
                if (over || !order.keepers || order.stored >= next) places = order.places;
            }
            if (places > next)
            {
                Record_* r = etcs_record_of(held.get());
                due = r && every && places - recorded >= every;
                if (due) r->Snapshot(st);
                all = etcs_entered_in_tree(held.get(), next);
            }
        }
        if (due && !st.whole() && !noted)
        {
            noted = true;
            ETCS_LOG("Shell::Record", "its Records are not whole, so only their hashes are kept and a resume "
                     "goes through every input. Hashes(" << rid << ") says what is missing.");
        }
        // The inputs a Record is after, it, and the ones that came meanwhile.
        for (size_t i = 0; ok && i < all.size(); ++i)
        {
            // What it lets go of may be in the values before it, so whoever keeps
            // those drops them, and none is named again.
            if (all[i].let_go) before.clear();
            const bool turn = due && all[i].place + 1 == st.seq;
            ok   = shell_say_input(stream, all[i], chain, i + 1 < all.size() && !turn);
            next = all[i].place + 1;
            if (ok && turn) { ok = shell_say_record(stream, st, before); recorded = st.seq; }
        }
        if (over) break;
        if (ok && all.empty()) ETCS::WaitCrossing(seen);
    }
    if (!ok) ETCS_LOG("Shell::Record", "nobody reads it any more: inputs after " << next << " are not kept.");
    if (stream.isOpen()) stream.closeWrite();
}

/*
 * <store>.Kept(<rid>) -> sh.Resume() -- put a kept run back, in a process that
 * was started with --resume. Without the flag nothing comes and nothing is done.
 *
 * It stands in the start script where the tree is made and nothing has entered
 * it yet: above whatever hands it inputs, and above Record.
 *
 *   1. The scripts this process was started with are the run's, or nothing is
 *      put back: its inputs were given to other entities. It says which moved.
 *   2. The newest Record that has values, if it fits what the script made.
 *   3. The inputs after it, or all of them when none fits, one by one through
 *      Enter, the way they came in the first time.
 *
 * IT STOPS AT THE FIRST THING THAT IS NOT WHAT WAS KEPT, and says which: an
 * input, by the chain that is kept with each, before it is handed over, the ones
 * a Record stands for too, before that is put back; a Record's values, before
 * the first is; and at each Record passed, the state hash and the data hash of
 * what stands here. The kept run stays as it is. What is back stays back, and
 * what enters from then on goes into a run of its own.
 */
DEFINE_STREAM_FUNC_CONSUME(Shell, Resume, Run)
{
    (void)data; (void)ctx;
    ETCS::RunSays  what;
    ETCS::RunWords w;
    bool           more = false;
    if (!etcs_run_hear(stream, what, w, more)) return;
    uint64_t    run = 0, places = 0, top = 0;
    std::string type, when;
    uint64_t    own = 0;
    w >> run >> places >> own >> top >> type >> when;
    auto say = [&](const std::string& line)
    {
        ETCS_LOG("Shell::Resume", line);
        std::cerr << "[resume] " << line << std::endl;
    };
    if (what != ETCS::RunSays::Start || !w.ok()) { say("what came is not a run."); return; }
    if (!run) { say("nothing is kept of RID:" + std::to_string(top) + ": this is a new run."); return; }

    bool on = etcs_run_hear(stream, what, w, more);
    std::vector<std::string> moved;
    std::map<std::string, std::string> kept;
    for (; on && what == ETCS::RunSays::Script; on = etcs_run_hear(stream, what, w, more))
    {
        std::string path, body;
        w >> path >> body;
        kept[path] = body;
    }
    for (const auto& s : ETCS::getLoader().start_scripts)
    {
        const auto was = kept.find(s.path);
        if (was == kept.end())         moved.push_back("'" + s.path + "' was not in it");
        else if (was->second != s.body) moved.push_back("'" + s.path + "' has changed since");
        if (was != kept.end()) kept.erase(was);
    }
    for (const auto& k : kept) moved.push_back("'" + k.first + "' is no longer in it");
    if (!moved.empty())
    {
        say("run " + std::to_string(run) + " of " + when + " began with other scripts, so nothing of it was put back and "
            "this is a new run. The old one is still kept.");
        for (const std::string& m : moved) say("  " + m + ".");
        self.RunRefused();
        while (on) on = etcs_run_hear(stream, what, w, more);
        return;
    }

    // Held for each look at it and never over an input (shell_enter).
    auto held = [top] { return ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), top); };
    auto head = [&held](uint64_t& at, uint64_t& chain)
    {
        ETCS::LifetimeHold h = held();
        Environmental_*    v = h ? etcs_environmental_of(h.get()) : nullptr;
        if (!v) return false;
        ETCS::EnteredOrder& order = v->TreeOrder();
        std::lock_guard<std::recursive_mutex> lk(order.mu);
        at = order.places; chain = order.chain;
        return true;
    };
    uint64_t at = 0, chain = 0;
    if (!head(at, chain)) { say("RID:" + std::to_string(top) + " takes no inputs: nothing was put back."); return; }
    if (at) { say(std::to_string(at) + " inputs came before it: it stands too late in the script, and nothing was put back."); return; }

    // `seen`: the kept inputs gone through so far, and `so_far` the chain
    // over them. While a Record waits to stand for them, none is handed over.
    uint64_t    seen = 0, so_far = 0, from = 0, entered = 0, checked = 0;
    bool        whole = false, renamed = false;
    std::string stopped;
    std::optional<ETCS::EnvironmentState> waits;
    ShellMembers members(top);
    for (; on && stopped.empty(); on = etcs_run_hear(stream, what, w, more))
    {
        if (what == ETCS::RunSays::End) { whole = !waits; break; }
        if (what == ETCS::RunSays::Record)
        {
            ETCS::RunRecord rec;
            rec.heard(w);
            ETCS::EnvironmentState st;
            st.seq = rec.place; st.chain = rec.chain; st.state_hash = rec.state_hash; st.data_hash = rec.data_hash;
            uint64_t    got = 0;
            std::string lost;
            for (; got < rec.values && etcs_run_hear(stream, what, w, more) && what == ETCS::RunSays::Value; ++got)
            {
                ETCS::EnvironmentValue one;
                uint64_t rid = 0, tag_hash = 0;
                std::string gone;
                w >> rid >> one.type >> tag_hash >> one.name >> one.value >> gone;
                if (lost.empty()) lost = gone;
                one.rid = rid;
                st.noteType(one.type, tag_hash);
                st.values.push_back(std::move(one));
            }
            if (got < rec.values || !w.ok()) break;
            const std::string at_record = "the Record at input " + std::to_string(rec.place);
            ETCS::LifetimeHold h = held();
            Record_*     r = h ? etcs_record_of(h.get()) : nullptr;
            Observable_* o = r ? static_cast<Observable_*>(h.get()->getInterfacePointer(ETCS::Buffer("Observable"))) : nullptr;
            if (!lost.empty()) { stopped = at_record + " names " + lost + ", and no store that is open has them"; continue; }
            if (rec.values)
            {
                const ETCS::Restoring fits = r ? r->Fits(st) : ETCS::Restoring::Untouched;
                if (fits == ETCS::Restoring::Differs) stopped = "the values of " + at_record + " are not the ones it was taken over";
                if (fits == ETCS::Restoring::Untouched)
                    say(at_record + " does not fit what the script made: going through every input instead.");
                if (fits == ETCS::Restoring::Same) { renamed = st.moved; waits = std::move(st); }
                continue;
            }
            if (rec.place != seen || rec.chain != so_far) { stopped = "the inputs before " + at_record + " are not the ones it was taken over"; continue; }
            if (waits && rec.place < waits->seq) continue;
            if (waits)
            {
                if (r->Restore(*waits) != ETCS::Restoring::Same) stopped = at_record + " was not taken back whole";
                from = rec.place;
                waits.reset();
            }
            if (!r || !o || !stopped.empty()) continue;
            head(at, chain);
            const bool same = chain == so_far, state = o->getHash() == rec.state_hash, data = renamed || r->DataHash() == rec.data_hash;
            ++checked;
            if (!same || !state || !data)
                stopped = "what stands here is not what " + at_record + " says. Same inputs: " + (same ? "yes" : "no")
                        + ". Same entities and tags: " + (state ? "yes" : "no") + ". Same values: " + (data ? "yes" : "no");
            continue;
        }
        if (what != ETCS::RunSays::Input) continue;
        uint64_t     place = 0, local = 0, let_go = 0, said = 0;
        ETCS::Buffer      input, action;
        std::string       hash, store;
        std::vector<char> bytes;
        w >> place >> local >> input >> hash >> store >> bytes >> let_go >> said >> action;
        const uint64_t next = ETCS::etcs_entered_link(so_far, local, input, action);
        bool same = w.ok() && place == seen && next == said, took = true, lost = false;
        if (same && !waits)
        {
            const uint64_t rid = members[local];
            ETCS::Content  beside;
            lost = !hash.empty() && bytes.empty();
            if (!hash.empty() && !lost) beside = ETCS::Content(std::move(bytes));
            same = lost || beside.hash == hash;
            took = same && !lost && (action.written ? shell_call(members, local, action, input, ctx) : shell_enter(rid, input, beside));
        }
        if (!same)      stopped = "input " + std::to_string(seen) + " is not the one that was kept";
        else if (lost)  stopped = "input " + std::to_string(seen) + " names bytes " + hash + " of " + store + ", and no store that is open has them";
        else if (!took) stopped = "input " + std::to_string(seen) + " was not taken";
        else { ++seen; so_far = next; entered += !waits; }
    }
    if (!stopped.empty()) self.RunRefused();
    if (stopped.empty() && !whole) stopped = "what was kept did not all come";
    head(at, chain);
    if (stopped.empty() && chain != so_far) stopped = "this build keeps the same inputs otherwise";
    // Nothing of it is back: this is a new run.
    self.PutBack(top, at ? Shell::KeptRun{ run, at, chain, from, !stopped.empty() } : Shell::KeptRun{});
    if (!stopped.empty())
        say("stopped: " + stopped + ". Run " + std::to_string(run) + " is kept as it is, and what enters now goes into a run of its own.");
    say("run " + std::to_string(run) + " of " + when + " is back at input " + std::to_string(at) + " of " + std::to_string(places) + ": "
        + (from ? "the Record at " + std::to_string(from) + " and " : std::string()) + std::to_string(entered) + " inputs. "
        + (checked ? "Hashes compared at Records: " + std::to_string(checked) + "." : std::string("No Record to compare hashes with.")));
    while (on && !whole) on = etcs_run_hear(stream, what, w, more);
}

/*
 * ── The next runtime in the same page ────────────────────────────────────
 *
 * sh.Follow(<rid>) -> sh.Resume(), where the start script would put a kept run
 * back: if another runtime leads in this page, take in everything that entered
 * its tree, and go on behind it until the two are the same with nothing left on
 * the way. Resume then returns, and the lines below it are the ones that take
 * the visitor's input. With nobody leading it ends at once, and they are the
 * next lines all the same. So both runtimes run one script.
 *
 * IT TAKES OVER ONLY FROM WHAT IT EQUALS. When the leader has said all there is,
 * it says at which place, and the chain and both hashes there. This one waits
 * until it stands at that place and compares its own. If one differs, or the run
 * can't be put in whole here, the page lets go of this runtime, and the leader
 * never stopped. There is one way past it to the lines below: the leader has
 * said that nothing came after a place where the two were the same.
 */
DEFINE_STREAM_FUNC_PRODUCE(Shell, Follow, Run)
{
    uint64_t rid = 0;
    data >> rid;
    auto over = [&] { return ctx.isInterrupted() || ctx.isTerminated(); };
    // What is here at `place`, once that many inputs are in it. False when they
    // won't be.
    auto stand = [&](uint64_t place, ETCS::EnvironmentState& st)
    {
        for (;;)
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            if (over() || self.WasRunRefused() || !stream.isOpen()) return false;
            if (shell_places(rid) >= place) break;
            ETCS::WaitCrossing(seen);
        }
        return shell_stands(rid, st);
    };
    const bool follows = next_runtime::follow();
    bool       done = false;
    for (bool on = follows; on && !done;)
    {
        const uint32_t     seen = ETCS::Crossings().load(std::memory_order_acquire);
        next_runtime::Word w;
        if (over() || self.WasRunRefused()) break;
        if (!next_runtime::heard(w)) { ETCS::WaitCrossing(seen); continue; }
        if (w.says == next_runtime::Says::Done)  done = true;
        if (w.says == next_runtime::Says::Frame) on = stream.writeRaw(w.bytes);
        if (w.says != next_runtime::Says::At)    continue;
        ShellStands there;
        w.bytes.readRaw(&there, sizeof there);
        ETCS::EnvironmentState st;
        on = stand(there.place, st) && there == ShellStands(st) && next_runtime::say(next_runtime::Says::Same);
    }
    if (follows && !done && !over())
    {
        next_runtime::leave();
        // Not one line further: those below would take over.
        for (;;)
        {
            const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
            if (over()) break;
            ETCS::WaitCrossing(seen);
        }
    }
    if (stream.isOpen()) stream.closeWrite();
}

/*
 * Lead(<rid>, <input>) -- be the runtime the next one follows. Runs until it is
 * told to stop, asleep while nobody asks.
 *
 * The follower is given everything from the first input, then each new one as it
 * enters. The two are compared, and the next one takes over, AT A PLACE WHERE
 * NOTHING IS PRESSED: the first from here on where every button and key that
 * went down in what `input` took has come up. A stroke ends whole in the runtime
 * it began in. The input that ends it is what wakes this, and while none does,
 * this runtime goes on and the other one keeps up.
 *
 * When the follower has answered an At with Same, this frame stops taking input.
 * What was on its way in still enters, and goes across with another At. One that
 * comes back with nothing entered since is the end of the run, and the follower
 * makes its picture. This one ends when it hears that the picture is up. If the
 * follower ends before that, it takes the visitor's input again and goes on.
 */
DEFINE_WORK_FUNC_TYPED(Shell, Lead, (uint64_t, rid), (uint64_t, input))
{
    (void)self;
    if (!next_runtime::lead()) { ETCS_LOG("Shell::Lead", "there is no page here for a next runtime."); return; }
    next_runtime::Frames  out;
    next_runtime::Pressed down;
    bool     on = false;          // somebody follows
    bool     due = false;         // an At is owed for what was said
    bool     same = false;        // the follower was the same at the last At
    bool     quiet = false;       // this frame takes no input any more
    bool     given = false;       // the follower has all of it, and its picture isn't up yet
    uint64_t next = 0;            // the first input not said yet
    uint64_t chain = 0;           // over those that were
    const auto quieten = [&quiet](bool q) { if (q != quiet) next_runtime::takes_input(!q); quiet = q; };
    for (;;)
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (ctx.isInterrupted() || ctx.isTerminated()) return;
        next_runtime::Word w;
        while (next_runtime::heard(w))
        {
            if (w.says == next_runtime::Says::Asks)
            {
                ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
                next = chain = 0;
                down = next_runtime::Pressed();
                same = given = false;
                on = due = held && shell_say_start(out, held.get(), Shell::KeptRun{ 1 }, "the runtime before this one");
            }
            if (w.says == next_runtime::Says::Same) same = on;
            if (w.says == next_runtime::Says::Shown) { next_runtime::leave(); return; }
            if (w.says == next_runtime::Says::Other)
            {
                on = given = false;
                std::cerr << "[swap] the next runtime does not take over, at input " << next
                          << ". This one goes on." << std::endl;
            }
        }
        if (on)
        {
            std::vector<ETCS::EnteredInput> all;
            ETCS::EnvironmentState    st;
            {
                // One look: the inputs, and what they came to.
                ETCS::LifetimeHold held = ETCS::etcs_hold_rid_anywhere(&ETCS::getLoader(), rid);
                Environmental_* v = held ? etcs_environmental_of(held.get()) : nullptr;
                if (!v) return;
                std::lock_guard<std::recursive_mutex> lk(v->TreeOrder().mu);
                all = etcs_entered_in_tree(held.get(), next);
                if (due || same) shell_stands(rid, st);
            }
            for (size_t i = 0; on && i < all.size(); ++i)
            {
                if (all[i].rid == input) down.take(all[i].input);
                on   = shell_say_input(out, all[i], chain, i + 1 < all.size());
                next = all[i].place + 1;
            }
            if (on && !down.none())
            {
                due  = due || same;
                same = false;
                quieten(false);
            }
            else if (on && same && quiet && all.empty())
            {
                // Nothing entered since the At that came back: it has all of it.
                on    = false;
                given = etcs_run_say(out, ETCS::RunSays::End, ETCS::RunWords(), false) && next_runtime::say(next_runtime::Says::Done);
            }
            else if (on && (due || same))
            {
                if (same) quieten(true);
                due = same = false;
                const ShellStands here(st);
                ETCS::Buffer b;
                b.writeRaw(&here, sizeof here);
                on = next_runtime::say(next_runtime::Says::At, b);
            }
        }
        // Nobody follows any more: this one goes on.
        if (!on && !given) quieten(false);
        ETCS::WaitCrossing(seen);
    }
}

// Front -- the page shows this runtime, and the one that led hears that it is up.
DEFINE_WORK_FUNC(Shell, Front)
{
    (void)self; (void)data; (void)ctx;
    next_runtime::front();
}

DEFINE_WORK_FUNC(Shell, Report)
{
    (void)ctx; (void)data;
    self.Report();
}

DEFINE_WORK_FUNC(Shell, Delete)
{
    (void)ctx; (void)data;
    self.Delete();
}

// ── SecretPrompt ─────────────────────────────────────────────────────────

// Ask <label> -- answers whether something is held now, and never what.
DEFINE_WORK_FUNC(SecretPrompt, Ask)
{
    const std::string label = data.restAsString();
    const bool ok = self.Ask(label, ctx);
    data.reset();
    data << ok;
}

DEFINE_WORK_FUNC(SecretPrompt, IsActive)
{
    (void)ctx;
    data.reset();
    data << self.IsActive();
}

DEFINE_WORK_FUNC(SecretPrompt, Reset)
{
    (void)ctx;
    data.reset();
    data << self.Reset();
}

DEFINE_WORK_FUNC(SecretPrompt, Delete)
{
    (void)ctx; (void)data;
    self.Delete();
}

#endif // SHELLPROVIDER_H__
