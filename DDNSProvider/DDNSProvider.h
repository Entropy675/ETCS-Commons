#ifndef DDNSPROVIDER_H__
#define DDNSPROVIDER_H__

#define ETCS_DLL_EXPORTS
#include "../../core_defs.h"
#include "../../ontology.h"
#include "Contract_DDNSProvider.h"

// What a verb answers in the call's buffer.
inline void answer(ETCS::Buffer& data, bool what) { data.reset(); data << what; }

// Open <host> <domain> <https relation> <dns relation>
DEFINE_WORK_FUNC(Namecheap, Open)   { (void)ctx; answer(data, self.Open(ETCS::Buffer(data))); }
DEFINE_WORK_FUNC(Namecheap, Close)  { (void)ctx; answer(data, self.Close()); }
DEFINE_WORK_FUNC(Namecheap, IsOpen) { (void)ctx; answer(data, self.IsOpen()); }
DEFINE_WORK_FUNC(Namecheap, Update) { answer(data, self.Update(ctx)); }
DEFINE_WORK_FUNC(Namecheap, Delete) { (void)data; (void)ctx; self.Delete(); }

#endif // DDNSPROVIDER_H__
