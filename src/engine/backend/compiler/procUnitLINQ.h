#ifndef _PROC_UNIT_LINQ_H__
#define _PROC_UNIT_LINQ_H__

#include "backend/compiler/value.h"

#include <functional>

struct ibByteCode;
struct ibParamRunUnit;

// ⭐ WHAT A PIPELINE OFFERS TO THE SOURCE IT READS, where the source can take it - a table of the base (ibValueQueryable). The
// interpreter asks a value whether it is one (ConvertToValue) and knows nothing more of it; any other value is walked whole
// and filtered by the loop. Here and not on ibValue: one class of all answers it.
class BACKEND_API ibLinqSource {
public:

	virtual ~ibLinqSource() = default;

	// The loop's `where`, as the instructions it was compiled to: [from, to) of the tape, the row in `rowSlot`, the answer in
	// `resultSlot`; `cell` reads, by frame and place, what they only read. True: the source narrowed itself.
	virtual bool NarrowByInstructions(const ibByteCode& byteCode, long from, long to,
		const ibParamRunUnit& rowSlot, const ibParamRunUnit& resultSlot,
		const std::function<const ibValue&(long frame, long slot)>& cell) = 0;

	// The block's `lock`, keyed by that `where`; from == to - none, the whole of it.
	virtual void LockByInstructions(const ibByteCode& byteCode, long from, long to,
		const ibParamRunUnit& rowSlot, const ibParamRunUnit& resultSlot, bool shared,
		const std::function<const ibValue&(long frame, long slot)>& cell) = 0;

	// A Join of rows in memory, `receiver`, with this. True: it joined them and `ret` is the answer.
	virtual bool DispatchLinqJoin(ibValue& receiver, ibValue& ret, ibValue** args, long n) = 0;
};

// ⭐⭐ THE PIPELINE SURFACE, DECLARED ONCE FOR EVERY CARRIER OF IT — a source of the base and every fold over it
// (ibValueQueryable), the tail of a pipeline in memory and its rows (procUnitLINQ.cpp): the same verbs offered after the
// dot. Name and help only, and no dispatch number: a pipeline op is invoked through OPER_CALL_LINQ by ENUM ID off the
// operand, never through CallAsFunc — a method number here would be a promise no carrier keeps. The list comes from the
// same table the emitter resolves against, so a new op appears here by itself.
inline void ibBindLinqMethods(ibValue::ibMemberTable& helper, const ibValue*)
{
	for (const ibValue::ibLinqMethodInfo& info : ibValue::GetLinqMethodTable())
		helper.AppendFunc(ibString(info.name), ibString(info.helper));
}

#endif // !_PROC_UNIT_LINQ_H__
