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

/*
 * ShellProvider -- one tag, and deliberately one.
 *
 *   Shell  -- the type you hand ETCS scripts to
 *             [Gate + Lifecycle]. One class, Shell.h; the
 *             platform fork is the Terminal, not the Shell -- the contract
 *             name says the role, not the terminal API (Shell.h).
 *
 * The surface is small because a shell is not a program: give it a script.
 * Everything expressive is in WHAT you run, not in how many verbs the shell
 * has.
 *
 * SHELL IS OPTIONAL, AND THAT FALLS OUT RATHER THAN BEING ENFORCED. A loader
 * with no modules boots and wires entities in C++ exactly as before; running an
 * .etcs script is what needs one of these. Nothing in core asks whether a Shell
 * exists, so its absence costs nothing.
 */

// ── Shell ────────────────────────────────────────────────────────────────

DEFINE_WORK_FUNC(Shell, Create)
{
    (void)ctx; (void)data;
    self.addTag(ETCS::Buffer("active"));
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
DEFINE_STREAM_FUNC_CONSUME(Shell, RunLines)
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

#endif // SHELLPROVIDER_H__
