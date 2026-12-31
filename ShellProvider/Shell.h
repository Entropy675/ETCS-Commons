#ifndef SHELL_H__
#define SHELL_H__

#include "../../core_defs.h"
#include "../../ontology.h"

#include <atomic>
#include <cstdlib>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

/*
 * THE FORK IS THE TERMINAL, AND NOTHING ELSE IS FORKED.
 *
 * There were two of this file -- WebShell.h and LinuxShell.h -- byte-identical
 * apart from the class name, the include guard, and which terminal header they
 * pulled in. Two copies of 240 lines, kept in step by hand, existing only so
 * that a typedef in the contract had two names to choose between. (The web copy
 * had already drifted: its header comment still told you the terminal was
 * LinuxTerminal.h.)
 *
 * What genuinely differs between a browser and a tty is raw mode, line editing,
 * history and completion -- all of which live in the Terminal headers, which
 * really are different (176 lines against 441). Both publish the same `lsh::`
 * surface, so the Shell above them never needed to know which it got. So the
 * platform selection happens HERE, on the one thing that has platform content,
 * and the type a script names is one class with one definition.
 *
 * This is the same shape Contract_ShellProvider.h already describes -- "the
 * concrete type is one of several possible backends and the contract name is
 * what survives the fork" -- applied to the thing that actually has backends.
 */
#if defined(_WIN32) || defined(WIN32)
#include "Win/WinTerminal.h"
#elif defined(__EMSCRIPTEN__)
#include "Web/WebTerminal.h"
#else
#include "Linux/LinuxTerminal.h"
#endif

// ---------------------------------------------------------------------------
// Shell — the type you hand ETCS scripts to.
//
// [Gate + Lifecycle]. A control thread is a script's execution, and that is
// core's: its signals, the members it detaches and their joining are the
// executor's (core/CommandExecutor.h, core/SignalContext.h). What a Shell adds
// is WHERE an execution stands -- anchored on this entity, inside a closure
// whose outer edge this shell holds -- so a raise from inside a script it is
// running ends that script and leaves the shell up for the next one.
//
// Its skin closes one way. Halt is the Gate's Close: a halted shell takes no
// more work and does not open again, the same one-way shape as Release and
// Delete.
//
// WHY THIS IS A PROVIDER TYPE AND NOT CORE. CommandExecutor stays exactly where
// it is: it defines how an ETCS command executes, which is a property of the
// language and belongs to the runtime. What is platform-specific is the SHELL
// -- raw mode, prompts, line editing, which terminal you are on -- and that had
// no home before this module, so it lived in ShellREPL.h wedged beside core
// behind an ETCS_LOADER guard. Here it is an ordinary provider type with an OS
// fork behind a contract name, exactly like GLFWWindow -> Window.
//
// The terminal itself is the platform header selected above, and is deliberately
// NOT a member of this type. A Shell's actions are the run layer -- give it a
// script -- while reading a keystroke is not a causal claim about anything and
// has no receiver worth naming. So the terminal is four function pointers this
// module publishes at registration, and this type is what a script names.
//
// So the split is: the command execution layer is core, the command RUN layer
// is a type. `Shell` is the contract name (Contract_ShellProvider.h) and every
// OS implementation unifies under it, which is what lets a script say
// `spawn ShellProvider::Shell sh` and mean the same thing everywhere.
//
// A ROOT SPAWNS A SHELL. What a script run here spawns is anchored on this
// shell; what it detaches is the executor's, each job on a Root of its own.
// ---------------------------------------------------------------------------
class Shell : public GateBase<Shell>,
                   public LifecycleBase<Shell>
{
public:
    WIRE_TYPE_IDENTITY(Shell);

    Shell()  = default;
    ~Shell() = default;

    // ── Gate_: a skin that closes one way ─────────────────────────────────

    bool OpenConcrete(const ETCS::Buffer&) override { return !Halted(); }
    bool CloseConcrete() override { Halt(); return true; }
    bool IsOpenConcrete() const override { return !Halted(); }

    /*
     * Stop taking work. True if THIS call placed the request, false if one
     * was already standing.
     *
     * The atomic is the latch and what Halted() reads; the "halted" tag is the
     * record of it on the state surface, written on the one winning
     * transition. The tag write emits an ordered event and blocks on it, so
     * from an ordering thread or inside a lifetime hold it is skipped and the
     * mark is made directly: Release reaches this from exactly there.
     */
    bool Halt()
    {
        if (m_halted.exchange(true, std::memory_order_acq_rel)) return false;
        if (!ETCS::EventNode::on_ordering_thread && ETCS::lifetime_hold_depth == 0)
            this->addTag(ETCS::Buffer("halted"));
        else
            ETCS::Entity::markStateChange(this, this->getRID());
        return true;
    }

    bool Halted() const { return m_halted.load(std::memory_order_acquire); }

    // ── The closure this shell runs scripts in ────────────────────────────

    /*
     * This shell's signal authority: three flags and the context that names
     * them, marked as a closure's outer edge (SignalContext::closure_root) and
     * parented to the process root.
     *
     * A BLOCK FROM THE ROOT ARENA, NEVER FREED, and that is what the mark
     * owes (core/SignalContext.h). A script this shell runs is handed this
     * context's ADDRESS, and a job that script detaches parents its own chain
     * to it and can run on after the script has returned. A copy on RunScript's
     * stack would be a read of a dead frame from that job's next signal check;
     * a member of this entity would be zeroed by a reclaim and handed to the
     * next Shell, which is not a crash but one shell's stop reaching another's
     * jobs. The root arena is released only when the module unloads, which
     * cannot happen while anything still holds its lifetime token.
     *
     * A boundary bounds who a raise REACHES, not who hears one: reads still
     * cross it upward, so a real SIGTERM stops everything inside.
     */
    ETCS::SignalContext& Signals()
    {
        if (Authority* a = m_authority.load(std::memory_order_acquire)) return a->sig;
        Authority* fresh = ETCS::MemoryArena::getInstance().allocate<Authority>();
        fresh->sig.tag          = ETCS::Buffer("shell");
        fresh->sig.interrupt    = &fresh->interrupt;
        fresh->sig.terminate    = &fresh->terminate;
        fresh->sig.user1        = &fresh->user1;
        fresh->sig.closure_root = true;
        fresh->sig.setParent(&ETCS::RootSignalContext());
        Authority* expected = nullptr;
        if (m_authority.compare_exchange_strong(expected, fresh, std::memory_order_acq_rel))
            return fresh->sig;
        return expected->sig;   // lost the race; ours is arena-owned and simply unused
    }

    /*
     * A name bound to a copy of its data, carried onto every child this shell
     * makes (Detach, below).
     *
     * BY VALUE: a pointer into the scope that bound it is a read of dead stack
     * by the time anything later looks. Refuses rather than truncates when the
     * data does not fit a Buffer -- a silently shortened value is a script that
     * half-works with nothing to say why.
     */
    bool Bind(const ETCS::Buffer& name, const char* data, size_t len)
    {
        if (!data || len >= ETCS::Buffer::bufsize) return false;
        std::lock_guard<std::mutex> lock(m_closureMutex);
        for (auto& e : m_closure)
            if (e.name == name) { e.data = ETCS::Buffer(data); return true; }
        m_closure.push_back(Binding{name, ETCS::Buffer(data)});
        return true;
    }

    bool Lookup(const ETCS::Buffer& name, ETCS::Buffer& out) const
    {
        std::lock_guard<std::mutex> lock(m_closureMutex);
        for (const auto& e : m_closure)
            if (e.name == name) { out = e.data; return true; }
        return false;
    }

    size_t ClosureSize() const
    {
        std::lock_guard<std::mutex> lock(m_closureMutex);
        return m_closure.size();
    }

    /*
     * Make a CHILD shell named for a script, carrying a copy of this shell's
     * bindings. Returns its RID, or 0 from a halted shell, which makes
     * nothing into a teardown.
     *
     * It starts nothing. Running a script alongside is the language's
     * `detach`, and that is the executor's from start to join.
     */
    uint64_t Detach(const ETCS::Buffer& script)
    {
        if (Halted()) return 0;
        Shell* child = this->addTag<Shell>();
        if (!child) return 0;
        child->m_script = script;
        {
            std::lock_guard<std::mutex> lock(m_closureMutex);
            std::lock_guard<std::mutex> clock(child->m_closureMutex);
            child->m_closure = m_closure;
        }
        return child->getRID();
    }

    // ── The run layer ─────────────────────────────────────────────────────

    /*
     * Run a script to completion on THIS thread.
     *
     * Reaches straight into core (ETCS::run_root_script) with no hook:
     * CommandExecutor.h arrives transitively through core_defs.h, so the entry
     * point is callable from here.
     *
     * The arms that make, bind and wire entities are in this build because
     * ShellProvider.h defines ETCS_SHELL_HOST. None of them changes memory
     * topology here: each raises the event the loader orders, as addTag<T>
     * does from any module.
     *
     * The ExecutionContext is anchored on THIS ENTITY rather than on a bare
     * Root, which is the point of the type existing: everything the script
     * spawns is owned by the shell that ran it, so a session's history is a
     * subtree.
     */
    bool RunScript(const std::string& path)
    {
        return Execute(path, true, [&](ETCS::ExecutionContext& ctx, ETCS::ExecuteStatus& status)
        { return ETCS::run_root_script(path, ctx, &status); });
    }

    /*
     * Run the lines of a script that is in no file, on THIS thread.
     *
     * What it is passed is what this shell was bound (Bind) to a live entity's
     * RID, by those names. Beside those it can name only what a script given to
     * Run has introduced, as any script here can. The names it introduces are
     * its own and end with it: two scripts from two hands may both call
     * something `kart`.
     *
     * An interrupt ends it at its next line (ends_on_signal). It is nobody's
     * detached child, so no root above it would stop it, and Execute sweeps
     * what it made.
     *
     * With `keep` the names it introduced are bound here afterwards, so the
     * next lines can go on with them.
     */
    bool RunText(const std::string& text, bool keep = false)
    {
        return Execute("lines", false, [&](ETCS::ExecutionContext& ctx, ETCS::ExecuteStatus& status)
        {
            ctx.ends_on_signal = true;
            std::vector<ETCS::RID> passed;
            {
                std::lock_guard<std::mutex> lock(m_closureMutex);
                for (const Binding& b : m_closure)
                {
                    const ETCS::RID rid = std::strtoull(b.data.c_str(), nullptr, 10);
                    ETCS::Entity*   e   = rid ? ETCS::resolve_entity_anywhere(rid) : nullptr;
                    if (!e) continue;
                    ctx.names[b.name.toString()] = ETCS::NameBinding{ rid, e->getSourceModule().toString(), e->getSourceTag().toString() };
                    passed.push_back(rid);
                }
            }
            std::istringstream in(text);
            const bool ok = ETCS::run_script(in, "lines", ctx, &status);
            // What it was passed is not its own to be swept with it.
            for (ETCS::RID rid : passed) ctx.owned_.erase(rid);
            if (keep)
                for (const auto& [name, b] : ctx.names)
                {
                    const std::string rid = std::to_string(b.rid);
                    Bind(ETCS::Buffer(name.c_str()), rid.c_str(), rid.size());
                }
            return ok;
        });
    }

    int LastStatus() const { return m_last_status; }

    // ── Runs put back (ShellProvider.h, Resume) ───────────────────────────

    // Which kept run a tree goes on with, how many of its inputs are in it, the
    // chain over them, and where the Record it came back from was taken. Run 0
    // is a new one. `own`: not all of the run is back, so what enters now goes
    // into a run of its own.
    struct KeptRun { uint64_t run = 0, places = 0, chain = 0, recorded = 0; bool own = false; };

    void PutBack(ETCS::RID top, KeptRun run)
    {
        std::lock_guard<std::mutex> lock(m_closureMutex);
        m_put_back[top] = run;
    }
    KeptRun ResumedAt(ETCS::RID top) const
    {
        std::lock_guard<std::mutex> lock(m_closureMutex);
        const auto at = m_put_back.find(top);
        return at == m_put_back.end() ? KeptRun{} : at->second;
    }

    // The run that is coming in won't be put in whole: it began with other
    // scripts, or something of it is not what was kept. What sends it may be asleep
    // until it is (Follow).
    void RunRefused() { m_run_refused.store(true, std::memory_order_release); ETCS::Cross(); }
    bool WasRunRefused() const { return m_run_refused.load(std::memory_order_acquire); }

private:
    template <typename F>
    bool Execute(const std::string& path, bool root, F&& run)
    {
        if (this->Halted()) return false;
        m_script = ETCS::Buffer(path.c_str());

        // Told to stop since the last run ended: that was for what the run left
        // going, which reads it there still. This one has signals of its own.
        Authority* last = m_authority.load(std::memory_order_acquire);
        if (last && (ETCS::SignalContext::raised(&last->interrupt) || ETCS::SignalContext::raised(&last->terminate))
            && !this->hasTag(ETCS::Buffer("active_scope_Run")))
            m_authority.compare_exchange_strong(last, nullptr, std::memory_order_acq_rel);

        // By address, not a copy: see Signals() on why it has to be stable.
        ETCS::SignalContext& sig = this->Signals();
        const ETCS::ScopeTag scope(this, "Run", sig);
        const Running        running(this);
        ETCS::ExecutionContext ctx(this, &sig);
        ctx.is_root = root;
        ctx.parent  = this->getRID();

        ETCS::ExecuteStatus status = ETCS::ExecuteStatus::Ok;
        const bool ok = run(ctx, status);
        m_last_status = static_cast<int>(status);
        if (!ok)
            ETCS_LOG("Shell", "script '" << path << "' stopped: "
                     << ETCS::execute_status_name(status));

        /*
 * THE SHELL DROPS THE CLOSURE. IT DOES NOT EXIT.
 *
 * This shell's context is a closure boundary (SignalContext::closure_root), so
 * a raise from inside a script this shell is running -- a window closing, a
 * `signal` at the prompt -- lands on THESE flags rather than on g_sig_int. The
 * boundary is what makes that raise mean "end this script", and this is what
 * ending it does: delete what it created, then stand the shell back up.
 *
 * MY OWN FLAGS, NOT THE WALK. isInterrupted() crosses the boundary upward, so
 * it also answers true for a genuine process SIGTERM -- and clearing on that
 * would have the shell swallow a real shutdown. raised() on the local pointers
 * asks the narrower question: was the raise addressed to THIS closure.
 *
 * Cleared afterwards, which is the whole difference between a boundary and a
 * kill switch. The script is over; the shell is not, and the next Run must not
 * inherit a standing interrupt from the last one.
 */
        const bool mine = ETCS::SignalContext::raised(sig.interrupt)
                       || ETCS::SignalContext::raised(sig.terminate);
        if (mine)
        {
            const ETCS::ExecSource src{path.c_str(), 0};
            const size_t gone = ETCS::dissolve_closure(ctx, src);
            ETCS_LOG("Shell", "closure of '" << path << "' ended -- " << gone
                     << " entit" << (gone == 1 ? "y" : "ies")
                     << " deleted, shell still up.");
            if (sig.interrupt) sig.interrupt->store(0, std::memory_order_release);
            if (sig.terminate) sig.terminate->store(0, std::memory_order_release);
        }
        return ok;
    }

public:
    /*
     * Ask the loader to create a type from ANY module, by its origin-affixed
     * name -- "RenderProvider::ImageSurface".
     *
     * Creation is the loader's alone (it is the only thing that may change
     * memory topology), but REQUESTING it is an event, and events cross the
     * boundary from module scope by design -- addTag<T> already does exactly
     * this through AddTagEvent. LoadEvent is present in a module build, so the
     * pathway is there; what was missing was anyone using it.
     */
    uint64_t SpawnForeign(const std::string& origin_tag)
    {
        const size_t sep = origin_tag.find("::");
        if (sep == std::string::npos)
        {
            ETCS_LOG("Shell", "spawn needs Provider::Tag, got '" << origin_tag << "'.");
            return 0;
        }
        const std::string key = origin_tag.substr(0, sep) + ":" + origin_tag.substr(sep + 2);
        try
        {
            ETCS::LoadEvent evt{key.c_str()};
            evt.root = this;
            ETCS::Entity* e = evt();
            if (!e) { ETCS_LOG("Shell", "loader refused '" << origin_tag << "'."); return 0; }
            // Observable to anything holding this entity: the spawn is a fact
            // about the shell's own history, and a tag is the record of one.
            this->addTag(ETCS::Buffer("spawned"));
            m_last_spawn = e->getRID();
            return m_last_spawn;
        }
        catch (const std::exception& ex)
        {
            ETCS_LOG("Shell", "spawn '" << origin_tag << "' threw: " << ex.what());
            return 0;
        }
    }

    void Report()
    {
        std::vector<std::pair<ETCS::Buffer, ETCS::RID>> kids;
        this->getTypedChildren(kids);
        ETCS_LOG("Shell", "RID:" << this->getRID()
                 << " script:'" << m_script.c_str()
                 << "' children:" << kids.size()
                 << " closure:" << this->ClosureSize()
                 << (this->Halted() ? " [halted]" : ""));
    }

    // ── Lifecycle_ ────────────────────────────────────────────────────────

    /*
     * Close the skin before anything is taken away: no more children made, no
     * more scripts run, and the console free for another shell.
     */
    void ReleaseConcrete()
    {
        this->Halt();
        this->LeaveConsole();
    }

    /*
     * A script this shell is running is stopped first, and the destroy waits
     * for its scope (Execute). A line of that script cannot wait for itself:
     * asked from there, the script ends, the shell is halted, and the body goes
     * with whatever owns it.
     */
    bool DeleteConcrete() override
    {
        if (ETCS::ScopeTag::anyActive(this)) this->Signals().interrupt->store(1, std::memory_order_release);
        for (const Running* r = t_running; r; r = r->outer)
            if (r->shell == this)
            {
                ETCS_LOG("Shell", "RID:" << this->getRID() << " was deleted by a line of the script it runs -- "
                         "halted, and it goes with its owner.");
                return false;
            }
        return ETCS::DestroyEvent{ "ShellProvider:Shell", this }();
    }

    void LeaveConsole()
    {
        if (!lsh::owns_console(this->getRID())) return;
        lsh::save_history();
        lsh::release_console(this->getRID());
    }

private:
    // The scripts on this thread, innermost first, and the shell each runs on.
    struct Running
    {
        const Shell*   shell;
        const Running* outer = t_running;
        explicit Running(const Shell* s) : shell(s) { t_running = this; }
        ~Running() { t_running = outer; }
    };
    static inline thread_local const Running* t_running = nullptr;

    struct Authority
    {
        ETCS::SignalFlag    interrupt{0};
        ETCS::SignalFlag    terminate{0};
        ETCS::SignalFlag    user1{0};
        ETCS::SignalContext sig;
    };
    struct Binding { ETCS::Buffer name; ETCS::Buffer data; };

    std::atomic<bool>       m_halted{false};
    std::atomic<Authority*> m_authority{nullptr};
    mutable std::mutex      m_closureMutex;
    std::vector<Binding>    m_closure;
    std::map<ETCS::RID, KeptRun> m_put_back;
    std::atomic<bool> m_run_refused{false};

    ETCS::Buffer m_script{""};
    int          m_last_status = 0;
    uint64_t     m_last_spawn  = 0;
};

#endif // SHELL_H__
