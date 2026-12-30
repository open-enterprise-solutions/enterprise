////////////////////////////////////////////////////////////////////////////
//	L4-2 — lambda expression recorder: script lexemes -> ibQueryAstExpr
//	(lambdaQueryAST.h). Conservative: any doubt = null = RAM path.
////////////////////////////////////////////////////////////////////////////

#include "lambdaQueryAST.h"

#include "core/query/queryAST.h"   // ibQueryAstExpr — the L4-1 AST the pushdown lowers
#include "backend/compiler/byteCode.h"       // the instructions the second recorder reads
#include "backend/compiler/compileContext.h" // DEF_VAR_CONST / DEF_VAR_NORET — how an operand names a pool
#include "core/compiler/codeDef.h"    // KEY_* script keyword ids / OPER_* opcodes

// ⭐⭐ THE SECOND GRAMMAR IS GONE. Until 2026-09-08 this file also held a recursive-descent parser
// over the LEXEMES — a whole precedence chain, its own bracket matching, its own re-assembly of
// two-character operators from adjacent delimiters — that built the SAME tree by reading the text a
// second time. Two readers of one language: every grammar change had to be made twice, and the
// second one late or not at all, which is exactly why LINQ lagged.
//
// It was retired by measurement, not by argument: both readers ran side by side, each journalled
// its verdict, and they produced the same TREE for every shape the language can express (32 of 32).
// The single divergence was the lexeme reader ACCEPTING `x.Code in (…)`, which the compiler
// answers with "Symbol expected ')'" — there is no `in` operator. A reader whose grammar is WIDER
// than the language records predicates the program does not contain, and that settled which of the
// two could be the authority.
//
// What is left below reads the INSTRUCTIONS. It is not a parser at all: it is the def-use walk the
// caret answer already runs on, asked a different question.

////////////////////////////////////////////////////////////////////////////
//	THE SAME TREE, FROM THE INSTRUCTIONS — see the header for why.
////////////////////////////////////////////////////////////////////////////

namespace {

// The def-use walk over a lambda's own body: an instruction names the slot it read, that slot was
// written by an earlier instruction, and the chain unwinds itself. Bounded to the body, so a slot
// number cannot be answered by a different frame's cell — the same guard the caret walk needs.
struct CodeCur {
	const ibByteCode& bc;
	// ⭐ NULL WHEN THE RANGE IS NOT A LAMBDA BODY. A chain compiled as a loop has its predicate as a
	// plain stretch of instructions in the enclosing frame — no function record, no parameter list —
	// so the row is named by its SLOT (rowSlot below) and the frame's own cells are named by whoever
	// is compiling. One reader, both shapes.
	const ibByteCode::ibByteFunction* fn;
	long from;          // the OPER_LFUNC itself, or the first instruction of the range
	long to;            // the OPER_ENDLFUNC, or one past the range
	ibString* refusal;
	// The one question the instructions cannot answer on their own — see NameOfSlot / the header.
	const std::function<ibString(long, long)>& nameOfOuter;
	// Set only for a range: the cell the row arrives in. Null = ask the function record, as before.
	const ibParamRunUnit* rowSlot = nullptr;

	ibQueryAstExprPtr Refuse(const ibChar* what, unsigned int at) const {
		if (refusal != nullptr && refusal->IsEmpty())
			*refusal = ibString::Format(ibT("%s (at %u)"), what, at);
		return nullptr;
	}

	// A lambda's body opens with its OPER_LFUNC, which writes nothing the body reads; a range opens with the body's own
	// first instruction — a where's read of the row's field (`g.Code`), which left out came back as the cell it lands
	// in, and the lock keyed by it as `&@cell = &c` (2026-11-26).
	long First() const { return fn != nullptr ? from + 1 : from; }

	// A slot at or below zero is THIS frame (procUnit.cpp, ResolveRead) — a temp carries
	// DEF_VAR_TEMP_COPY or DEF_VAR_TEMP_MOVE rather than a depth, and all land on the same cell.
	static long long FrameOf(const ibParamRunUnit& p) {
		return p.m_numArray <= 0 ? 0 : p.m_numArray;
	}
	static bool SameSlot(const ibParamRunUnit& a, const ibParamRunUnit& b) {
		return FrameOf(a) == FrameOf(b) && a.m_numIndex == b.m_numIndex;
	}

	// 🛑 A CELL NUMBER IS ONLY A NAME WITHIN ITS OWN FRAME. This used to scan the lambda's locals by
	// index alone, so a captured `Limit` — which arrives as `frame 1, cell 0` — was answered with
	// cell 0 of the LAMBDA, i.e. the row parameter, and `x.Article > Limit` recorded as
	// `Article > &x`. The tree existed, translated, and asked a different question; comparing the
	// two recorders by whether they ANSWERED could never have caught it (2026-09-08).
	//
	// The outer frames are not in the bytecode yet (the enclosing function is still being compiled),
	// so their names come from whoever passed nameOfOuter — see the header.
	ibString NameOfSlot(const ibParamRunUnit& p) const {
		const long long frame = FrameOf(p);
		if (frame != 0 || fn == nullptr)
			return nameOfOuter ? nameOfOuter((long)frame, (long)p.m_numIndex) : ibString();

		for (const auto& var : fn->m_listLocals)
			if ((long long)var.m_slotIndex == p.m_numIndex)
				return var.m_strRealName;
		return ibEmptyString;
	}

	// 🛑 THE ROW IS RECOGNISED BY ITS NAME, NOT BY ITS CELL NUMBER. Parameter 0 does live at cell 0,
	// so "cell 0 is the row" reads like a fact — and it is one only while nothing ELSE lands there.
	// Measured 2026-09-08: a captured name the body never writes also came back as cell 0, so
	// `x.Article > Limit` was read as a comparison against THE ROW and refused. Names are what the
	// language gave these two things to tell them apart; the cell number is an implementation
	// detail they happen to share. (Same family as the caret walk's `Data` at cell zero.)
	bool IsRowSlot(const ibParamRunUnit& p) const {
		// A range says its row outright — there is no parameter list to compare a name against.
		if (rowSlot != nullptr)
			return SameSlot(p, *rowSlot);
		if (fn == nullptr || fn->m_listParam.empty() || FrameOf(p) != 0)
			return false;
		const ibString name = NameOfSlot(p);
		// ⭐ EITHER PARAMETER IS A ROW when there are two — a join ON is `(s, a) => s.k <op> a.k`, and
		// both sides name a row. Which side is which is read off the comparison by whoever consumes
		// the tree, not out of the names.
		if (name.IsEmpty())
			return false;
		for (const ibByteCode::ibByteParam& param : fn->m_listParam)
			if (name.CmpNoCase(param.m_strName) == 0)
				return true;
		return false;
	}
};

// A Column with an EMPTY path is the row itself, before any member has been read. A sentinel rather
// than a node kind of its own: GET_A appends to it, and a bare one left at the end is the same
// refusal the lexeme recorder gives for a row used as a value.
ibQueryAstExprPtr MakeRowMarker()
{
	return ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
}

bool IsRowMarker(const ibQueryAstExprPtr& e)
{
	return e && e->m_kind == ibQueryAstExprKind::Column && e->m_path.empty();
}

ibQueryAstExprPtr ResolveSlot(const CodeCur& c, const ibParamRunUnit& slot, int depth);

// 🛑 AN INSTRUCTION THAT PRODUCES NOTHING IS NOT A PRODUCER, and matching on the slot alone is not
// enough to tell: a block marker and an argument marker carry ALL-ZERO operands, which read as slot
// zero — a perfectly ordinary slot. The caret walk learned this the hard way (scriptComplete.cpp,
// where it took real modules from 19% to 66%); this reader needs the same rule, or the scan stops at
// the first structural instruction that happens to sit on the number it is looking for.
//
// So the opcode has to CLAIM the slot. Everything claimed is either translated below or refused by
// name; everything unclaimed is stepped over and the search goes on.
bool ClaimsItsSlot(short oper)
{
	switch (oper) {
	case OPER_EQ: case OPER_NE: case OPER_LS:
	case OPER_GT: case OPER_LE: case OPER_GE: case OPER_IN:
	case OPER_AND: case OPER_OR: case OPER_NOT: case OPER_INVERT:
	case OPER_ADD: case OPER_SUB: case OPER_MULT: case OPER_DIV: case OPER_MOD:
	case OPER_GET_A: case OPER_GET_SCOPE: case OPER_LET: case OPER_CONST:
	case OPER_CALL: case OPER_CALL_METHOD: case OPER_CALL_LINQ: case OPER_CALL_LAMBDA:
	case OPER_GET_ARRAY:
		return true;
	default:
		return false;
	}
}

// One instruction, one node. Everything the tree needs is an operand of the instruction that
// produced the slot — which is why this reads the OPCODE and never the text.
ibQueryAstExprPtr NodeOf(const CodeCur& c, const ibByteUnit& code, int depth)
{
	const short oper = code.m_numOper % TYPE_DELTA1;

	const auto binary = [&](ibQueryAstExprKind kind) -> ibQueryAstExprPtr {
		ibQueryAstExprPtr lhs = ResolveSlot(c, code.m_param2, depth + 1);
		if (!lhs) return nullptr;
		ibQueryAstExprPtr rhs = ResolveSlot(c, code.m_param3, depth + 1);
		if (!rhs) return nullptr;
		// 🛑 THE ROW MARKER MUST NOT TRAVEL AS AN OPERAND. It stands for "the row, before any member
		// was read", and comparing it — `x = x` — is exactly the shape the lexeme reader refuses.
		// Checking only the FINISHED tree let it through inside a Compare, which is the same class of
		// mistake as checking a value and not the verb that produced it.
		if (IsRowMarker(lhs) || IsRowMarker(rhs))
			return c.Refuse(ibT("the row itself is used as a value; a column has to be named"),
				code.m_numString);
		auto e = ibQueryAstExpr::Make(kind);
		e->m_lhs = lhs;
		e->m_rhs = rhs;
		e->m_col = code.m_numString;
		return e;
	};

	switch (oper) {

	case OPER_EQ: case OPER_NE: case OPER_LS:
	case OPER_GT: case OPER_LE: case OPER_GE: {
		ibQueryAstExprPtr e = binary(ibQueryAstExprKind::Compare);
		if (!e) return nullptr;
		e->m_cmp = oper == OPER_EQ ? ibQueryCompareOp::Eq
			: oper == OPER_NE ? ibQueryCompareOp::Ne
			: oper == OPER_LS ? ibQueryCompareOp::Lt
			: oper == OPER_LE ? ibQueryCompareOp::Le
			: oper == OPER_GT ? ibQueryCompareOp::Gt
			: ibQueryCompareOp::Ge;
		return e;
	}

	// One item of `x in (…)`, a list among them: the query's own IN, which reads a list by its elements.
	case OPER_IN: {
		ibQueryAstExprPtr e = binary(ibQueryAstExprKind::In);
		if (!e) return nullptr;
		e->m_list.push_back(std::move(e->m_rhs));
		e->m_rhs = nullptr;
		return e;
	}

	case OPER_AND: case OPER_OR: {
		ibQueryAstExprPtr e = binary(ibQueryAstExprKind::Logical);
		if (!e) return nullptr;
		e->m_isOr = (oper == OPER_OR);
		return e;
	}

	case OPER_ADD: case OPER_SUB: case OPER_MULT: case OPER_DIV: case OPER_MOD: {
		ibQueryAstExprPtr e = binary(ibQueryAstExprKind::Arith);
		if (!e) return nullptr;
		e->m_arith = oper == OPER_ADD ? ibQueryArithOp::Add
			: oper == OPER_SUB ? ibQueryArithOp::Sub
			: oper == OPER_MULT ? ibQueryArithOp::Mul
			: oper == OPER_DIV ? ibQueryArithOp::Div
			: ibQueryArithOp::Mod;
		return e;
	}

	// `-x` is `0 - x`: the query's arithmetic has no sign of its own.
	case OPER_INVERT: {
		ibQueryAstExprPtr inner = ResolveSlot(c, code.m_param2, depth + 1);
		if (!inner) return nullptr;
		if (IsRowMarker(inner))
			return c.Refuse(ibT("the row itself is used as a value; a column has to be named"),
				code.m_numString);
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Arith);
		e->m_arith = ibQueryArithOp::Sub;
		e->m_lhs = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_lhs->m_literal = ibVariant(ibNumber(0));
		e->m_rhs = inner;
		e->m_col = code.m_numString;
		return e;
	}

	case OPER_NOT: {
		ibQueryAstExprPtr inner = ResolveSlot(c, code.m_param2, depth + 1);
		if (!inner) return nullptr;
		if (IsRowMarker(inner))
			return c.Refuse(ibT("the row itself is used as a value; a column has to be named"),
				code.m_numString);
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
		e->m_lhs = inner;
		e->m_col = code.m_numString;
		return e;
	}

	// A member read: the receiver is the chain so far, the name is the next segment. A member of the row is a column;
	// a member of a value from outside is that value still.
	case OPER_GET_A:
	case OPER_GET_SCOPE: {
		const long nameIdx = (long)code.m_param3.m_numIndex;
		if (nameIdx < 0 || (size_t)nameIdx >= c.bc.m_listConst.size())
			return c.Refuse(ibT("a member read with no name"), code.m_numString);

		ibQueryAstExprPtr owner = ResolveSlot(c, code.m_param2, depth + 1);
		if (!owner) return nullptr;
		const ibString member = c.bc.m_listConst[(size_t)nameIdx].GetString();

		// ⭐ ONE PARAMETER, READ OFF THE VALUE AT THE LAMBDA'S ADDRESS MEMBER BY MEMBER — `Limits.Max`, and
		// `SessionParameters.Company` in a role's restriction, the way the guides write it (access-rights.md). The fold
		// reads it once per query (valueQueryable.cpp, CollectCaptured). A bare `SessionParameters` is a member too: of
		// the binding that provides it (OPER_GET_SCOPE), which the text does not write and the name leaves out.
		if (owner->m_kind == ibQueryAstExprKind::Param) {
			auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
			e->m_capturedFrame = owner->m_capturedFrame;
			e->m_capturedSlot  = owner->m_capturedSlot;
			e->m_path = owner->m_path;
			e->m_path.push_back(member);
			e->m_paramName = oper == OPER_GET_SCOPE ? member : owner->m_paramName + ibT(".") + member;
			e->m_col = code.m_numString;
			return e;
		}
		if (owner->m_kind != ibQueryAstExprKind::Column || oper == OPER_GET_SCOPE)
			return c.Refuse(ibT("a member of a value the query cannot see"), code.m_numString);

		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		e->m_path = owner->m_path;
		e->m_path.push_back(member);
		e->m_col = code.m_numString;
		return e;
	}

	// Forwarding steps: the value IS whatever the slot they read turned out to be.
	case OPER_LET: case OPER_CONST:
		return ResolveSlot(c, code.m_param2, depth + 1);

	case OPER_CALL: case OPER_CALL_METHOD: case OPER_CALL_LINQ: case OPER_CALL_LAMBDA:
		return c.Refuse(ibT("a call inside the predicate"), code.m_numString);

	case OPER_GET_ARRAY:
		return c.Refuse(ibT("an indexed element"), code.m_numString);

	default:
		break;
	}

	return c.Refuse(ibT("a construct the query subset does not cover"), code.m_numString);
}

// A POOL CONSTANT AS THE TEXT WROTE IT — the compiler puts nothing in the pool but a lexem's value
// (FindConst) and a member's spelling (GetConstString), and the cache reads back only those
// (byteCodeAOT.cpp, ReadConstValue), so each is a primitive — a literal.
ibVariant LiteralOf(const ibValue& constant)
{
	switch (constant.GetType()) {
	case ibValueTypes::TYPE_BOOLEAN: return ibVariant(constant.GetBoolean());
	case ibValueTypes::TYPE_NUMBER:  return ibVariant(constant.GetNumber());
	case ibValueTypes::TYPE_DATE:    return ibVariant(constant.GetDate());
	case ibValueTypes::TYPE_STRING:  return ibVariant(ibString(constant.GetString()));
	default:                         return ibVariant(constant.GetType());   // Undefined, Null
	}
}

// `?(c, a, b)` WRITES ITS ANSWER TWICE - If c, Let a, Goto over, Let b: the If and the first Let of the choice whose second
// Let stands at `last`. False: that Let ends no choice.
bool FindChoice(const CodeCur& c, long last, long& test, long& then)
{
	const std::vector<ibByteUnit>& code = c.bc.m_listCode;
	const auto oper = [&code](long at) { return code[at].m_numOper % TYPE_DELTA1; };
	if (oper(last) != OPER_LET)
		return false;
	for (long over = last - 1; over > c.First() + 1; --over)
		if (oper(over) == OPER_GOTO && code[over].m_param1.m_numIndex == last + 1 && oper(over - 1) == OPER_LET
		    && CodeCur::SameSlot(code[over - 1].m_param1, code[last].m_param1))
			for (test = over - 2; test >= c.First(); --test)
				if (oper(test) == OPER_IF && code[test].m_param2.m_numIndex == over + 1) {
					then = over - 1;
					return true;
				}
	return false;
}

// 🛑⭐⭐ THE BODY IS READ ONLY WHERE EVERY INSTRUCTION OF IT IS KNOWN. A slot is resolved to its last writer, which is its value while
// the instructions run one after another; past a jump, a call or an instruction this reader does not name, it is only the last
// of several. Stepped over in silence, `-r.Quantity < -10` compared a cell nothing had filled and `?(all, 1000000, 10)` was
// its second answer for everyone - in a role's restriction, the rows it forbids (2026-12-30). Refused, the condition is
// answered in memory, by the code itself.
//
// The jumps known: a choice's (FindChoice), and those of `and` / `or` over a right side that cannot change the answer, which
// end at the operator that joins the two.
bool IsReadable(const CodeCur& c)
{
	const std::vector<ibByteUnit>& code = c.bc.m_listCode;
	const auto oper = [&](long at) -> short {
		return at >= c.First() && at < c.to ? code[at].m_numOper % TYPE_DELTA1 : OPER_NOP;
	};
	const auto joins = [&](long at, short by, const ibParamRunUnit& left) {
		return oper(at) == by && CodeCur::SameSlot(code[at].m_param2, left);
	};
	int answers = 0;
	for (long ip = c.First(); ip < c.to; ++ip) {
		const ibByteUnit& unit = code[ip];
		switch (const short what = oper(ip)) {
		case OPER_NOP: case OPER_FUNC_LOCAL: case OPER_FUNC_PARAM: case OPER_CTX_BEGIN: case OPER_CTX_END: case OPER_SET_TYPE:
			break;
		case OPER_RET:
			if (++answers > 1)
				return c.Refuse(ibT("the body does more than return one expression"), unit.m_numString) != nullptr;
			break;
		case OPER_IF: {
			const long to = unit.m_param2.m_numIndex;
			long test = ibNOT_FOUND, then = ibNOT_FOUND;
			const bool chooses = oper(to - 1) == OPER_GOTO
				&& FindChoice(c, code[to - 1].m_param1.m_numIndex - 1, test, then) && test == ip;
			if (!chooses && !joins(to, OPER_AND, unit.m_param1)
			    && !(oper(ip + 1) == OPER_GOTO && to == ip + 2 && joins(code[ip + 1].m_param1.m_numIndex, OPER_OR, unit.m_param1)))
				return c.Refuse(ibT("a branch"), unit.m_numString) != nullptr;
			break;
		}
		case OPER_GOTO: {
			const long to = unit.m_param1.m_numIndex;
			long test = ibNOT_FOUND, then = ibNOT_FOUND;
			if (!(oper(ip - 1) == OPER_IF && oper(to) == OPER_OR)
			    && !(to > c.First() && to <= c.to && FindChoice(c, to - 1, test, then) && then == ip - 1))
				return c.Refuse(ibT("a branch"), unit.m_numString) != nullptr;
			break;
		}
		case OPER_CALL: case OPER_CALL_METHOD: case OPER_CALL_LINQ: case OPER_CALL_LAMBDA:
			return c.Refuse(ibT("a call inside the predicate"), unit.m_numString) != nullptr;
		default:
			if (!ClaimsItsSlot(what))
				return c.Refuse(ibT("a construct the query subset does not cover"), unit.m_numString) != nullptr;
			if (CodeCur::FrameOf(unit.m_param1) != 0)
				return c.Refuse(ibT("a value from outside is written"), unit.m_numString) != nullptr;
			break;
		}
	}
	return true;
}

// What wrote this slot, searched backwards inside the lambda's own body.
ibQueryAstExprPtr ResolveSlot(const CodeCur& c, const ibParamRunUnit& slot, int depth)
{
	if (depth > 64)
		return c.Refuse(ibT("an expression nested past any reasonable depth"), 0);

	// A CONSTANT IS ITS OWN ANSWER — no producer to look for.
	if (slot.m_numArray == DEF_VAR_CONST) {
		if (slot.m_numIndex < 0 || (size_t)slot.m_numIndex >= c.bc.m_listConst.size())
			return c.Refuse(ibT("a constant that is not in the pool"), 0);
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = LiteralOf(c.bc.m_listConst[(size_t)slot.m_numIndex]);
		return e;
	}

	for (long ip = c.to - 1; ip >= c.First(); --ip) {
		const ibByteUnit& code = c.bc.m_listCode[(size_t)ip];
		if (!ClaimsItsSlot(code.m_numOper % TYPE_DELTA1))
			continue;
		if (!CodeCur::SameSlot(code.m_param1, slot))
			continue;
		if (long test, then; FindChoice(c, ip, test, then)) {
			auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Case);
			const ibQueryAstExprPtr when = ResolveSlot(c, c.bc.m_listCode[(size_t)test].m_param1, depth + 1);
			const ibQueryAstExprPtr held = when ? ResolveSlot(c, c.bc.m_listCode[(size_t)then].m_param2, depth + 1) : nullptr;
			e->m_else = held ? ResolveSlot(c, code.m_param2, depth + 1) : nullptr;
			if (!e->m_else)
				return nullptr;
			if (IsRowMarker(when) || IsRowMarker(held) || IsRowMarker(e->m_else))
				return c.Refuse(ibT("the row itself is used as a value; a column has to be named"), code.m_numString);
			e->m_cases.emplace_back(when, held);
			e->m_col = code.m_numString;
			return e;
		}
		return NodeOf(c, code, depth);
	}

	// Nothing in the body wrote it, so it came from outside: the row itself, or a captured value.
	if (c.IsRowSlot(slot))
		return MakeRowMarker();

	const ibString name = c.NameOfSlot(slot);

	// ⭐⭐ IN RANGE MODE A NAME IS NOT NEEDED AT ALL. The predicate of a loop reads locals of the very
	// frame it runs in, and those are written OUTSIDE the range — so there is no producer to find and
	// no symbol table to consult. There does not have to be: the operand already says WHERE the value
	// is, and that is what the fold reads. The name that goes on the node is for diagnostics and for
	// the lowering's map key, nothing more.
	// ⭐⭐ A NAME IS NOT NEEDED AT ALL, and that is what lets the tree go unstored. The operand already
	// says WHERE the value is — a frame and a cell — and that is what the fold reads. A name is only
	// wanted so a human, and the lowering's own map, have something to call it; where there is none
	// (a range's own frame, or a lambda whose enclosing symbol table is not compiled yet) the
	// coordinates stand on their own.
	auto p = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
	p->m_paramName = name.IsEmpty()
		? ibString::Format(ibT("@cell%d_%d"), (int)CodeCur::FrameOf(slot), (int)slot.m_numIndex)
		: name;
	// …AND WHERE IT LIVES, which the instruction just said. The fold reads the value straight out of
	// that frame instead of searching the frames for the name (queryAST.h, m_capturedFrame).
	p->m_capturedFrame = (long)CodeCur::FrameOf(slot);
	p->m_capturedSlot  = (long)slot.m_numIndex;
	return p;
}

} // namespace

std::shared_ptr<ibQueryAstExpr> ibBuildLambdaQueryAstFromCode(
	const ibByteCode& byteCode, long funcIndex, ibString* outRefusal,
	const std::function<ibString(long, long)>& nameOfOuter)
{
	if (outRefusal != nullptr)
		outRefusal->clear();

	if (funcIndex < 0 || (size_t)funcIndex >= byteCode.m_listFunc.size())
		return nullptr;

	const ibByteCode::ibByteFunction& fn = byteCode.m_listFunc[(size_t)funcIndex];
	// One parameter is a predicate over a row; TWO are a join ON — `(s, a) => s.k <op> a.k` — where
	// both are rows and the side tells them apart. Nothing else is a query.
	if (fn.m_listParam.empty() || fn.m_listParam.size() > 2)
		return nullptr;

	// ⚠ THE BODY'S BOUNDS COME OFF THE OPENING INSTRUCTION, not off the function entry. The bytecode
	// entry carries only where the body BEGINS (m_lCodeLine, the OPER_LFUNC); where it ends is
	// stamped into that instruction's own operand at compile time (procUnit.cpp reads it the same
	// way to skip the body at module-init).
	const long from = fn.m_lCodeLine;
	if (from < 0 || (size_t)from >= byteCode.m_listCode.size())
		return nullptr;

	const long to = (long)byteCode.m_listCode[(size_t)from].m_param2.m_numIndex;
	if (to <= from || (size_t)to >= byteCode.m_listCode.size())
		return nullptr;

	const CodeCur c{ byteCode, &fn, from, to, outRefusal, nameOfOuter };
	if (!IsReadable(c))
		return nullptr;

	// The body's answer is what it RETURNS, and the return names its slot — so the tree is that slot
	// resolved. A body with no return has nothing to translate.
	for (long ip = to - 1; ip > from; --ip) {

		const ibByteUnit& code = byteCode.m_listCode[(size_t)ip];
		if ((code.m_numOper % TYPE_DELTA1) != OPER_RET)
			continue;
		if (code.m_param1.m_numArray == DEF_VAR_NORET)
			return c.Refuse(ibT("the body returns nothing"), code.m_numString);

		ibQueryAstExprPtr expr = ResolveSlot(c, code.m_param1, 0);
		if (!expr)
			return nullptr;
		if (IsRowMarker(expr))
			return c.Refuse(ibT("the row itself is used as a value; a column has to be named"),
				code.m_numString);
		return expr;
	}

	return c.Refuse(ibT("the body does more than return one expression"), 0);
}

std::shared_ptr<ibQueryAstExpr> ibBuildQueryAstFromRange(
	const ibByteCode& byteCode, long from, long to,
	const ibParamRunUnit& rowSlot, const ibParamRunUnit& resultSlot,
	ibString* outRefusal, const std::function<ibString(long, long)>& nameOfSlot)
{
	if (outRefusal != nullptr)
		outRefusal->clear();

	if (from < 0 || to <= from || (size_t)to > byteCode.m_listCode.size())
		return nullptr;

	// No function record and no `Return` to look for: a range ANSWERS with a slot, and the tree is
	// that slot resolved. Everything else — the column walk, the operators, the literals, the
	// captures — is the same reader, because it was never about lambdas; it was about instructions.
	const CodeCur c{ byteCode, nullptr, from, to, outRefusal, nameOfSlot, &rowSlot };
	if (!IsReadable(c))
		return nullptr;

	ibQueryAstExprPtr expr = ResolveSlot(c, resultSlot, 0);
	if (!expr)
		return nullptr;
	if (IsRowMarker(expr))
		return c.Refuse(ibT("the row itself is used as a value; a column has to be named"), 0);
	return expr;
}

////////////////////////////////////////////////////////////////////////////
//	Saying a tree out loud — see ibDescribeQueryAst in the header for why.
////////////////////////////////////////////////////////////////////////////

namespace {

ibString DescribeNode(const ibQueryAstExprPtr& e);

ibString JoinPath(const std::vector<ibString>& path)
{
	ibString out;
	for (const ibString& seg : path) {
		if (!out.IsEmpty()) out << ibT('.');
		out << seg;
	}
	return out;
}

ibString DescribeList(const std::vector<ibQueryAstExprPtr>& items)
{
	ibString out;
	for (const ibQueryAstExprPtr& item : items) {
		if (!out.IsEmpty()) out << ibT(", ");
		out << DescribeNode(item);
	}
	return out;
}

const ibChar* CompareWord(ibQueryCompareOp op)
{
	switch (op) {
	case ibQueryCompareOp::Eq: return ibT("=");
	case ibQueryCompareOp::Ne: return ibT("<>");
	case ibQueryCompareOp::Lt: return ibT("<");
	case ibQueryCompareOp::Le: return ibT("<=");
	case ibQueryCompareOp::Gt: return ibT(">");
	case ibQueryCompareOp::Ge: return ibT(">=");
	}
	return ibT("?");
}

const ibChar* ArithWord(ibQueryArithOp op)
{
	switch (op) {
	case ibQueryArithOp::Add: return ibT("+");
	case ibQueryArithOp::Sub: return ibT("-");
	case ibQueryArithOp::Mul: return ibT("*");
	case ibQueryArithOp::Div: return ibT("/");
	case ibQueryArithOp::Mod: return ibT("%");
	}
	return ibT("?");
}

ibString DescribeNode(const ibQueryAstExprPtr& e)
{
	if (!e)
		return ibT("-");

	switch (e->m_kind) {

	case ibQueryAstExprKind::Column: {
		// The dotted path as written. A path that starts behind a CAST says so, because two columns
		// with the same name off different casts are not the same column.
		const ibString path = JoinPath(e->m_path);
		return e->m_arg ? DescribeNode(e->m_arg) + ibT(".") + path : path;
	}

	// A literal is quoted when it IS a string, so `x.Code = "100"` and `x.Code = 100` do not render
	// the same — the whole point of a canonical form is that two different trees look different.
	case ibQueryAstExprKind::Literal:
		return e->m_literal.GetType() == ibValueTypes::TYPE_STRING
			? ibString(ibT("\"")) + ibString(e->m_literal.GetString()) + ibT("\"")
			: ibString(e->m_literal.GetString());

	// A capture shows its ADDRESS, because that is what the fold now reads — and a rendering that
	// hid it would agree with a tree that still searches for the name.
	case ibQueryAstExprKind::Param:
		return e->m_capturedFrame > 0
			? ibString::Format(ibT("&%s@%d:%d"), e->m_paramName,
				(int)e->m_capturedFrame, (int)e->m_capturedSlot)
			: ibT("&") + e->m_paramName;

	case ibQueryAstExprKind::Value:
		return ibT("value(") + JoinPath(e->m_path) + ibT(")");

	case ibQueryAstExprKind::Compare:
		return ibT("(") + DescribeNode(e->m_lhs) + ibT(" ") + CompareWord(e->m_cmp) + ibT(" ")
		     + DescribeNode(e->m_rhs) + ibT(")");

	case ibQueryAstExprKind::Arith:
		return ibT("(") + DescribeNode(e->m_lhs) + ibT(" ") + ArithWord(e->m_arith) + ibT(" ")
		     + DescribeNode(e->m_rhs) + ibT(")");

	case ibQueryAstExprKind::Logical:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_isOr ? ibT(" OR ") : ibT(" AND "))
		     + DescribeNode(e->m_rhs) + ibT(")");

	case ibQueryAstExprKind::Not:
		return ibT("NOT ") + DescribeNode(e->m_lhs);

	case ibQueryAstExprKind::In:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_negated ? ibT(" NOT IN (") : ibT(" IN ("))
		     + (e->m_subquery ? ibString(ibT("<subquery>")) : DescribeList(e->m_list)) + ibT("))");

	case ibQueryAstExprKind::Like:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_negated ? ibT(" NOT LIKE ") : ibT(" LIKE "))
		     + DescribeNode(e->m_rhs) + ibT(")");

	case ibQueryAstExprKind::IsNull:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_negated ? ibT(" IS NOT NULL)") : ibT(" IS NULL)"));

	case ibQueryAstExprKind::Between:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_negated ? ibT(" NOT BETWEEN ") : ibT(" BETWEEN "))
		     + DescribeNode(e->m_low) + ibT(" AND ") + DescribeNode(e->m_high) + ibT(")");

	case ibQueryAstExprKind::Refs:
		return ibT("(") + DescribeNode(e->m_lhs) + (e->m_negated ? ibT(" NOT REFS ") : ibT(" REFS "))
		     + JoinPath(e->m_path) + ibT(")");

	case ibQueryAstExprKind::Cast:
		return ibT("CAST(") + DescribeNode(e->m_arg) + ibT(" AS ") + JoinPath(e->m_path) + ibT(")");

	case ibQueryAstExprKind::Func:
		return ibString::Format(ibT("fold#%d(%s%s)"), (int)e->m_func,
			e->m_distinctArg ? ibT("DISTINCT ") : ibT(""),
			e->m_star ? ibString(ibT("*")) : DescribeNode(e->m_arg));

	case ibQueryAstExprKind::ScalarCall:
		return ibString::Format(ibT("call#%d(%s)"), (int)e->m_scalar, DescribeList(e->m_args));

	case ibQueryAstExprKind::Case: {
		ibString out = ibT("CASE");
		for (const std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>& branch : e->m_cases)
			out << ibT(" WHEN ") << DescribeNode(branch.first) << ibT(" THEN ") << DescribeNode(branch.second);
		if (e->m_else) out << ibT(" ELSE ") << DescribeNode(e->m_else);
		return out + ibT(" END");
	}
	}

	// A kind added later renders as its number rather than silently as something else — the rule the
	// AOT serialiser learned the hard way, where an unknown kind read as "not translatable".
	return ibString::Format(ibT("<kind %d>"), (int)e->m_kind);
}

} // namespace

ibString ibDescribeQueryAst(const std::shared_ptr<ibQueryAstExpr>& expr, bool withAddresses)
{
	const ibString said = DescribeNode(expr);
	if (withAddresses)
		return said;

	// Drop `@frame:slot` after a capture. Taken off the finished line rather than threaded through
	// twenty-three recursive calls, and safe to do here because the format is this file's own: the
	// suffix follows `&<identifier>`, and an identifier cannot contain `@`.
	ibString out;
	out.reserve(said.length());
	for (size_t i = 0; i < said.length(); ++i) {
		if (said[i] != ibT('@')) { out << said[i]; continue; }
		size_t j = i + 1;
		while (j < said.length() && (ibIsDigit(said[j]) || said[j] == ibT(':'))) ++j;
		i = j - 1;   // skip the coordinate; the loop's ++i lands on the first char after it
	}
	return out;
}
