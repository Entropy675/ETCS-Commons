#ifndef ACCOUNTPROVIDER_H__
#define ACCOUNTPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_AccountProvider.h"
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

static inline void answer(ETCS::Buffer& data, bool ok)               { data.reset(); data << ok; }
static inline void answer(ETCS::Buffer& data, const std::string& s)  { data.reset(); data.writeString(s.c_str()); }

// A list longer than one answer holds is said as far as it fits.
static inline void answer_list(ETCS::Buffer& data, const std::string& all, char gap)
{
    answer(data, all.size() < ETCS::Buffer::bufsize ? all : all.substr(0, all.rfind(gap, ETCS::Buffer::bufsize - 2)));
}

// ── Accounts: the host's ────────────────────────────────────────────────────
DEFINE_WORK_FUNC(Accounts, Use)       { (void)ctx; ETCS::RID db = 0; data >> db; answer(data, self.Use(db)); }
DEFINE_WORK_FUNC(Accounts, Open)      { (void)ctx; const ETCS::Buffer site = data; answer(data, self.Open(site)); }
DEFINE_WORK_FUNC(Accounts, Close)     { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(Accounts, IsOpen)    { (void)ctx; answer(data, self.IsOpen()); }
DEFINE_WORK_FUNC(Accounts, Invite)    { (void)ctx; std::string a; data >> a; answer(data, self.Invite(a)); }
DEFINE_WORK_FUNC(Accounts, Epoch)     { (void)ctx; std::string e; data >> e; answer(data, self.Epoch(e)); }
DEFINE_WORK_FUNC(Accounts, EndEpoch)  { (void)ctx; std::string e; data >> e; answer(data, self.EndEpoch(e)); }
DEFINE_WORK_FUNC(Accounts, Whose)     { (void)ctx; std::string k; data >> k; answer(data, self.Whose(k)); }
// Grant <address> <module> [bought|made]
DEFINE_WORK_FUNC(Accounts, Grant)
{ (void)ctx; std::string a, m, how; data >> a >> m >> how; answer(data, self.Grant(a, m, how.empty() ? std::string("bought") : how)); }
DEFINE_WORK_FUNC(Accounts, Owns)      { (void)ctx; std::string a; data >> a; answer_list(data, self.Owns(a), ','); }
DEFINE_WORK_FUNC(Accounts, Recover)   { (void)ctx; std::string a, b; data >> a >> b; answer(data, self.Recover(a, b)); }
DEFINE_WORK_FUNC(Accounts, Settle)    { (void)ctx; std::string a, b; data >> a >> b; answer(data, self.Settle(a, b)); }
DEFINE_WORK_FUNC(Accounts, Cancel)    { (void)ctx; std::string a; data >> a; answer(data, self.Cancel(a)); }
DEFINE_WORK_FUNC(Accounts, Count)     { (void)ctx; const int64_t n = self.Count(); data.reset(); data << n; }
// NextLetter -- the RID of a letter that waits to be sent, or 0.
DEFINE_WORK_FUNC(Accounts, NextLetter){ (void)ctx; const ETCS::RID l = self.NextLetter(); data.reset(); data << l; }
DEFINE_WORK_FUNC(Accounts, Delete)    { (void)data; (void)ctx; self.Delete(); }

// accounts.Letters() -> mail.Post() -- the RID of each letter as it comes to be
// sent, one to a frame, until it is stopped. Asleep between them on the
// crossing word, which a letter asked for moves, and so does a signal. Every
// other crossing moves it too, so the rows are asked only once a letter has
// been (Accounts::asked).
DEFINE_STREAM_FUNC_PRODUCE(Accounts, Letters, LetterRid)
{
    (void)data;
    self.Retry();                   // what a relay did not take before
    uint64_t looked = 0;
    while (true)
    {
        const uint32_t seen = ETCS::Crossings().load(std::memory_order_acquire);
        if (ctx.isInterrupted() || ctx.isTerminated() || !stream.isOpen()) return;
        const uint64_t asked = self.asked();
        const ETCS::RID letter = asked == looked ? 0 : self.NextLetter();
        if (!letter) { looked = asked; ETCS::WaitCrossing(seen); continue; }
        ETCS::Buffer b;
        b << letter;
        if (!stream.writeRaw(b)) return;
    }
}

// ── Letter: for whatever sends it ───────────────────────────────────────────
DEFINE_WORK_FUNC(Letter, To)      { (void)ctx; answer(data, self.To()); }
DEFINE_WORK_FUNC(Letter, Subject) { (void)ctx; answer(data, self.Subject()); }
DEFINE_WORK_FUNC(Letter, Body)    { (void)ctx; answer(data, self.Body()); }
// Sent <1|0> -- the relay took it, or it waits for another try. It goes either
// way.
DEFINE_WORK_FUNC(Letter, Sent)    { (void)ctx; bool taken = false; data >> taken; const bool ok = self.Sent(taken); answer(data, ok); if (ok) self.Delete(); }

// ── What stands under an Accounts, for the host's scripts ───────────────────
DEFINE_WORK_FUNC(Account, Open)      { (void)ctx; answer(data, self.Open(ETCS::Buffer())); }
DEFINE_WORK_FUNC(Account, Close)     { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(Account, IsOpen)    { (void)ctx; answer(data, self.IsOpen()); }
DEFINE_WORK_FUNC(Login, Open)        { (void)ctx; answer(data, self.Open(ETCS::Buffer())); }
DEFINE_WORK_FUNC(Login, Close)       { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(Login, IsOpen)      { (void)ctx; answer(data, self.IsOpen()); }
DEFINE_WORK_FUNC(SessionKey, Close)  { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(SessionKey, IsOpen) { (void)ctx; answer(data, self.IsOpen()); }

// ── Desk: a guest's requests, in Keys.h's form (Accounts::Ask) ──────────────
DEFINE_WORK_FUNC(Desk, SignUp)         { (void)ctx; self.Ask("SignUp", data); }
DEFINE_WORK_FUNC(Desk, SignIn)         { (void)ctx; self.Ask("SignIn", data); }
DEFINE_WORK_FUNC(Desk, SignOut)        { (void)ctx; self.Ask("SignOut", data); }
DEFINE_WORK_FUNC(Desk, EndKey)         { (void)ctx; self.Ask("EndKey", data); }
DEFINE_WORK_FUNC(Desk, Renew)          { (void)ctx; self.Ask("Renew", data); }
DEFINE_WORK_FUNC(Desk, Forgot)         { (void)ctx; self.Ask("Forgot", data); }
DEFINE_WORK_FUNC(Desk, NewPassword)    { (void)ctx; self.Ask("NewPassword", data); }
DEFINE_WORK_FUNC(Desk, ChangePassword) { (void)ctx; self.Ask("ChangePassword", data); }
DEFINE_WORK_FUNC(Desk, NewAddress)     { (void)ctx; self.Ask("NewAddress", data); }
DEFINE_WORK_FUNC(Desk, ConfirmAddress) { (void)ctx; self.Ask("ConfirmAddress", data); }
DEFINE_WORK_FUNC(Desk, Enter)          { (void)ctx; self.Ask("Enter", data); }
DEFINE_WORK_FUNC(Desk, Owned)          { (void)ctx; self.Ask("Owned", data); }
DEFINE_WORK_FUNC(Desk, Open)           { (void)ctx; answer(data, self.Open(ETCS::Buffer())); }
DEFINE_WORK_FUNC(Desk, Close)          { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(Desk, Delete)         { (void)data; (void)ctx; self.Delete(); }

// ── Member: the person's ────────────────────────────────────────────────────
// A secret is an argument by name: @typed, a Private that holds it.
//
// In a page, what came of a request is told to the page too, as an
// `etcs-account` event on its document: the verb, whether it went, and while
// signed in the account's id, its address and the token that opens rooms
// (Member::Token). `more` is what a verb has besides.
static inline void page_told(const char* verb, Member& self, bool ok, const std::string& more = std::string())
{
#if defined(__EMSCRIPTEN__)
    const std::string who = self.Who(), address = self.Address(), token = self.PageToken();
    MAIN_THREAD_EM_ASM({
        document.dispatchEvent(new CustomEvent('etcs-account',
            ({ detail: ({ verb: UTF8ToString($0), ok: !!$1, who: UTF8ToString($2), address: UTF8ToString($3),
                          token: UTF8ToString($4), more: UTF8ToString($5) }) })));
    }, verb, ok, who.c_str(), address.c_str(), token.c_str(), more.c_str());
#else
    (void)verb; (void)self; (void)ok; (void)more;
#endif
}
static inline void told(ETCS::Buffer& data, const char* verb, Member& self, bool ok)
{
    answer(data, ok);
    page_told(verb, self, ok);
}
DEFINE_WORK_FUNC(Member, At)     { (void)ctx; ETCS::RID d = 0; std::string s; data >> d >> s; told(data, "At", self, self.At(d, s)); }
DEFINE_WORK_FUNC(Member, Loader) { (void)ctx; std::string e; data >> e; answer(data, self.Loader(e)); }
DEFINE_WORK_FUNC(Member, SignUp)
{ (void)ctx; std::string a; ETCS::RID code = 0, pw = 0; data >> a >> code >> pw; told(data, "SignUp", self, self.SignUp(a, code, pw)); }
DEFINE_WORK_FUNC(Member, SignIn)
{ (void)ctx; std::string a; ETCS::RID pw = 0; data >> a >> pw; told(data, "SignIn", self, self.SignIn(a, pw)); }
DEFINE_WORK_FUNC(Member, Forgot)    { (void)ctx; std::string a; data >> a; told(data, "Forgot", self, self.Forgot(a)); }
DEFINE_WORK_FUNC(Member, NewPassword)
{ (void)ctx; std::string a; ETCS::RID code = 0, pw = 0; data >> a >> code >> pw; told(data, "NewPassword", self, self.NewPassword(a, code, pw)); }
DEFINE_WORK_FUNC(Member, ChangePassword)
{ (void)ctx; std::string a; ETCS::RID now = 0, next = 0; data >> a >> now >> next; told(data, "ChangePassword", self, self.ChangePassword(a, now, next)); }
DEFINE_WORK_FUNC(Member, NewAddress)
{ (void)ctx; std::string a, b; ETCS::RID pw = 0; data >> a >> pw >> b; told(data, "NewAddress", self, self.NewAddress(a, pw, b)); }
DEFINE_WORK_FUNC(Member, ConfirmAddress) { (void)ctx; ETCS::RID code = 0; data >> code; told(data, "ConfirmAddress", self, self.ConfirmAddress(code)); }
DEFINE_WORK_FUNC(Member, SignOut)   { (void)ctx; told(data, "SignOut", self, self.SignOut()); }
DEFINE_WORK_FUNC(Member, EndOthers) { (void)ctx; told(data, "EndOthers", self, self.EndOthers()); }
DEFINE_WORK_FUNC(Member, Renew)     { (void)ctx; std::string e; data >> e; answer(data, self.Renew(e)); }
DEFINE_WORK_FUNC(Member, Who)       { (void)ctx; answer(data, self.Who()); }
// Token <url> -- for a link from this runtime into a room there (Peer.As).
DEFINE_WORK_FUNC(Member, Token)     { (void)ctx; std::string u; data >> u; answer(data, self.Token(u)); }
DEFINE_WORK_FUNC(Member, Owned)     { (void)ctx; const std::string all = self.Owned(); answer_list(data, all, ' '); page_told("Owned", self, true, all); }
// Resume -- a page's kept session, after a reload.
DEFINE_WORK_FUNC(Member, Resume)    { (void)ctx; told(data, "Resume", self, self.Resume()); }
// Announce -- the last line of a page's start script: the page may ask now.
DEFINE_WORK_FUNC(Member, Announce)  { (void)ctx; answer(data, true); page_told("Ready", self, true); }
DEFINE_WORK_FUNC(Member, IsOpen)    { (void)ctx; answer(data, self.IsOpen()); }
DEFINE_WORK_FUNC(Member, Delete)    { (void)data; (void)ctx; self.Delete(); }

// Public -- the public half, as hex.
DEFINE_WORK_FUNC(Signer, Public)    { (void)ctx; answer(data, etcs_account::hex(self.Public())); }

#endif // ACCOUNTPROVIDER_H__
