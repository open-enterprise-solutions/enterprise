////////////////////////////////////////////////////////////////////////////
//	L4-1 — text query language parser (queryParser.h)
////////////////////////////////////////////////////////////////////////////

#include "queryParser.h"

#include "core/query/queryRefusal.h"   // ibQueryRefusal — the text does not read: where and why, as data
#include "core/query/queryRender.h"    // ibQuerySourceName — the name a joined table is read by
#include "core/query/queryRewrite.h"   // ibQueryMentionsAggregate — a TOTALS figure has to fold something
#include "core/description/typeDescription.h"   // ibTypeDescription — what a CAST to a primitive converts to
#include "core/fiber/fiber.h"          // StackLow — a parenthesized expression is native recursion

#include "core/localization/dictionary.h"   // _() — the refusals' words

#include <algorithm>
#include <iterator>

namespace {

// A TOKEN that is an aggregate call — the keyword question is the keyword table's
// (ibIsAggregateKeyword); this only says "and it is a keyword at all".
bool IsAggregateKw(const ibQueryToken& t)
{
	return t.m_kind == ibQueryTokenKind::Keyword && ibIsAggregateKeyword(t.m_keyword);
}

// ⭐ THE PRIMITIVES A CAST CONVERTS TO, named as the value registry names them — the `Number` a script writes in
// `New TypeDescription("Number")`, not a second vocabulary kept here.
const ibValueTypes s_castPrimitives[] = {
	ibValueTypes::TYPE_NUMBER, ibValueTypes::TYPE_STRING, ibValueTypes::TYPE_DATE, ibValueTypes::TYPE_BOOLEAN };

// …and a date's composition, as the word that qualifies `Date(…)`.
const std::pair<ibDateFractions, const ibChar*> s_dateFractions[] = {
	{ ibDateFractions_Date, ibT("Date") }, { ibDateFractions_Time, ibT("Time") }, { ibDateFractions_DateTime, ibT("DateTime") } };

// The primitive a Cast names, with its qualifiers. False = the target is not a primitive (a narrowing CAST).
// True with `wrong` set = a primitive qualified in a way it cannot be, said in words the parser raises.
//
// No qualifier limits nothing, as for a type a script names (ibValueTypeDescription::Unqualified): a Number
// is not rounded, a String not cut, a Date keeps its time.
bool ReadCastPrimitive(const ibQueryAstExpr& cast, ibTypeDescription& type, ibString& wrong)
{
	if (cast.m_kind != ibQueryAstExprKind::Cast || cast.m_path.size() != 1)
		return false;
	const ibValueTypes* const vt = std::find_if(std::begin(s_castPrimitives), std::end(s_castPrimitives),
		[&cast](ibValueTypes t) { return cast.m_path.front().IsSameAs(ibString(GetNameObjectFromVT(t)), false); });
	if (vt == std::end(s_castPrimitives))
		return false;

	std::vector<unsigned int> numbers;
	std::vector<ibString>     words;
	for (const ibQueryAstExprPtr& q : cast.m_args) {
		if (!q || q->m_kind != ibQueryAstExprKind::Literal)
			continue;
		if (q->m_literal.GetType() == ibValueTypes::TYPE_NUMBER) numbers.push_back(static_cast<unsigned int>(q->m_literal.GetNumber().ToUInt()));
		else                                                     words.push_back(q->m_literal.GetString());
	}

	ibQualifierNumber number(0, 0);
	ibQualifierDate   date(ibDateFractions_DateTime);
	ibQualifierString text(0);
	switch (*vt) {
	case ibValueTypes::TYPE_NUMBER:
		if (!words.empty() || numbers.size() > 2 || (!numbers.empty() && (numbers[0] == 0 || numbers[0] > MAX_PRECISION_NUMBER))
		    || (numbers.size() == 2 && numbers[1] > numbers[0]))
			wrong = ibString::Format(_("a Number is qualified by its digits and the digits after the point: Number(15, 2), at most %d digits"),
				MAX_PRECISION_NUMBER);
		else if (!numbers.empty())
			number = ibQualifierNumber(static_cast<unsigned char>(numbers[0]), static_cast<unsigned char>(numbers.size() > 1 ? numbers[1] : 0));
		break;
	case ibValueTypes::TYPE_STRING:
		if (!words.empty() || numbers.size() > 1 || (!numbers.empty() && numbers[0] > MAX_LENGTH_STRING))
			wrong = ibString::Format(_("a String is qualified by its length: String(50), at most %d; none for an unlimited one"),
				MAX_LENGTH_STRING);
		else if (!numbers.empty())
			text = ibQualifierString(static_cast<unsigned short>(numbers[0]));
		break;
	case ibValueTypes::TYPE_DATE: {
		const auto fraction = words.size() == 1
			? std::find_if(std::begin(s_dateFractions), std::end(s_dateFractions),
				[&words](const std::pair<ibDateFractions, const ibChar*>& f) { return words[0].IsSameAs(f.second, false); })
			: std::end(s_dateFractions);
		if (!numbers.empty() || words.size() > 1 || (words.size() == 1 && fraction == std::end(s_dateFractions)))
			wrong = _("a Date is qualified by what it holds: Date(Date), Date(Time) or Date(DateTime)");
		else if (fraction != std::end(s_dateFractions))
			date = ibQualifierDate(fraction->first);
		break;
	}
	default:
		if (!cast.m_args.empty())
			wrong = _("a Boolean takes no qualifier");
		break;
	}
	type = ibTypeDescription(GetIdByVT(*vt), ibTypeDescription::ibTypeData(number, date, text));
	return true;
}

// A field of one of these sources, read where it stands — `C.Price`, not under a CAST.
bool IsFieldOf(const ibQueryAstExpr& e, const std::vector<ibString>& aliases)
{
	return e.m_kind == ibQueryAstExprKind::Column && !e.m_arg && e.m_path.size() > 1
		&& std::any_of(aliases.begin(), aliases.end(), [&e](const ibString& alias) { return e.m_path.front().IsSameAs(alias, false); });
}

// Does the expression read a field of one of these sources anywhere inside it?
bool ReadsAnyOf(const ibQueryAstExpr& e, const std::vector<ibString>& aliases)
{
	if (IsFieldOf(e, aliases))
		return true;
	bool found = false;
	ibQueryForEachOperand(e, [&found, &aliases](const ibQueryAstExprPtr& child) {
		if (!found && child && ReadsAnyOf(*child, aliases)) found = true;
	});
	return found;
}

// Does the condition refuse a row whose sources here are all NULL? A comparison with a NULL is no answer, and an AND
// that holds one is none: `B.Ref = C.Item`, `B.Ref = C.Item AND C.Active`.
bool RefusesTheNullOf(const ibQueryAstExpr& on, const std::vector<ibString>& aliases)
{
	if (on.m_kind == ibQueryAstExprKind::Logical && !on.m_isOr)
		return (on.m_lhs && RefusesTheNullOf(*on.m_lhs, aliases)) || (on.m_rhs && RefusesTheNullOf(*on.m_rhs, aliases));
	return on.m_kind == ibQueryAstExprKind::Compare
		&& ((on.m_lhs && IsFieldOf(*on.m_lhs, aliases)) || (on.m_rhs && IsFieldOf(*on.m_rhs, aliases)));
}

} // namespace

std::vector<ibString> ibQueryCastPrimitiveWords()
{
	std::vector<ibString> words;
	for (const ibValueTypes vt : s_castPrimitives)
		words.push_back(GetNameObjectFromVT(vt));
	return words;
}

bool ibQueryCastType(const ibQueryAstExpr& cast, ibTypeDescription& type)
{
	ibString wrong;
	return ReadCastPrimitive(cast, type, wrong) && wrong.IsEmpty();
}

ibQueryAstExprPtr ibQueryMakeCast(ibQueryAstExprPtr value, const ibTypeDescription& type)
{
	if (type.GetClsidCount() != 1)
		return nullptr;
	const ibValueTypes* const found = std::find_if(std::begin(s_castPrimitives), std::end(s_castPrimitives),
		[&type](ibValueTypes t) { return GetIdByVT(t) == type.GetFirstClsid(); });
	if (found == std::end(s_castPrimitives))
		return nullptr;
	const ibValueTypes vt = *found;

	auto cast = ibQueryAstExpr::Make(ibQueryAstExprKind::Cast);
	cast->m_arg  = std::move(value);
	cast->m_path = { GetNameObjectFromVT(vt) };
	auto qualify = [&cast](const ibVariant& q) {
		auto literal = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		literal->m_literal = q;
		cast->m_args.push_back(literal);
	};
	// Only what limits something is written: `Number`, `String` and `Date` alone limit nothing (ReadCastPrimitive).
	if (vt == ibValueTypes::TYPE_NUMBER && type.GetPrecision() > 0) {
		qualify(ibVariant(ibNumber(type.GetPrecision())));
		if (type.GetScale() > 0) qualify(ibVariant(ibNumber(type.GetScale())));
	}
	else if (vt == ibValueTypes::TYPE_STRING && type.GetLength() > 0)
		qualify(ibVariant(ibNumber(type.GetLength())));
	else if (vt == ibValueTypes::TYPE_DATE && type.GetDateFraction() != ibDateFractions_DateTime) {
		for (const std::pair<ibDateFractions, const ibChar*>& f : s_dateFractions)
			if (f.first == type.GetDateFraction()) qualify(ibVariant(ibString(f.second)));
	}
	return cast;
}

//////////////////////////////////////////////////////////////////////
// token cursor helpers
//////////////////////////////////////////////////////////////////////

bool ibQueryParser::AcceptKw(ibQueryKeyword kw)
{
	if (Cur().IsKeyword(kw)) { ++m_pos; return true; }
	return false;
}

void ibQueryParser::ExpectKw(ibQueryKeyword kw, const ibChar* what)
{
	if (!AcceptKw(kw))
		ThrowQueryException(Cur(), ibString::Format(_("expected %s"), what));
}

bool ibQueryParser::AcceptPunct(ibChar c)
{
	if (Cur().IsPunct(c)) { ++m_pos; return true; }
	return false;
}

void ibQueryParser::ExpectPunct(ibChar c, const ibChar* what)
{
	if (!AcceptPunct(c))
		ThrowQueryException(Cur(), ibString::Format(_("expected %s"), what));
}

// L4's refusal, in L4's variety. The token carries the span, so it rides out as data and a consumer
// can put a caret on it rather than reading the number out of a translated sentence.
void ibQueryParser::ThrowQueryException(const ibQueryToken& at, const ibString& msg) const
{
	// ⚠ THE NUMBER A PERSON READS IS 1-BASED; the one that travels as DATA is not. The lexer converts
	// the line (`GetCurrentLine() + 1`) and leaves the column as the raw offset, which a caret wants —
	// so only the SENTENCE is shifted here. Printing the raw offset made every reported position one
	// character short of the token it named, which reads as "the parser is pointing at the space before
	// the problem" and costs whoever is reading the log an argument with their own arithmetic.
	throw ibQueryRefusal(at.m_col, at.m_line,
		ibString::Format(_("Query syntax error at line %u (position %u): %s"), at.m_line, at.m_col + 1, msg));
}

//////////////////////////////////////////////////////////////////////
// entry
//////////////////////////////////////////////////////////////////////

// WHAT ANOTHER DIALECT CALLS BY A WORD OF ITS OWN is called so here - said with the refusal: whoever writes by habit has the word at hand,
// and not a place in the text alone.
static ibString WithAdvice(const ibString& refusal, const ibString& word)
{
	const auto isOne = [&word](std::initializer_list<const ibChar*> words) {
		return std::any_of(words.begin(), words.end(), [&word](const ibChar* one) { return word.IsSameAs(one, false); });
	};
	ibString advice;
	if (isOne({ ibT("ROW_NUMBER"), ibT("DENSE_RANK"), ibT("NTILE") }))
		advice = _("A row's number is RECORDAUTONUMBER(Field), its place is RANK(Field DESC)");
	else if (isOne({ ibT("ROLLUP"), ibT("CUBE") }))
		advice = _("The same rows grouped several ways are GROUP BY GROUPING SETS ((A, B), (A), ())");
	else if (isOne({ ibT("LIMIT"), ibT("FETCH"), ibT("OFFSET") }))
		advice = _("The first rows alone are SELECT FIRST 10 ...");
	else if (isOne({ ibT("COALESCE"), ibT("NVL"), ibT("IFNULL") }))
		advice = _("A value in place of NULL is ISNULL(Field, 0)");
	return advice.IsEmpty() ? refusal : refusal + ibT(". ") + advice;
}

// The word itself, or the one before it: `FROM Catalog.X LIMIT 5` stops at the number, LIMIT taken for the table's name in the query.
void ibQueryParser::RefuseRest() const
{
	const ibString refusal = _("unexpected text after the query");
	const ibString advised = WithAdvice(refusal, Cur().m_text);
	ThrowQueryException(Cur(), advised != refusal || m_pos == 0 ? advised : WithAdvice(refusal, m_toks[m_pos - 1].m_text));
}

ibQuerySelectPtr ibQueryParser::Parse(const ibString& queryText)
{
	ibQueryLexer lexer;
	m_toks = lexer.Tokenize(queryText);
	m_pos = 0;

	ibQuerySelectPtr sel = ParseSelectStatement();

	AcceptPunct(ibT(';'));   // a lone trailing separator is punctuation, not a second statement

	if (!Cur().IsEnd())
		RefuseRest();

	return sel;
}

ibQueryPackage ibQueryParser::ParsePackage(const ibString& queryText)
{
	ibQueryLexer lexer;
	m_toks = lexer.Tokenize(queryText);
	m_pos = 0;

	ibQueryPackage package;

	// Empty text is an empty package, not an error: the constructor opens on nothing
	// and builds from nothing, which is the same road as building from something.
	if (Cur().IsEnd())
		return package;

	for (;;) {
		// ⭐⭐ A PACKAGE-LEVEL LINK, written where a statement would be:
		// `LINK Sales LEFT JOIN Plan ON …`.
		//
		// It relates the NAMED results of this package and belongs to the package, not to any
		// statement — nothing is added to anybody's FROM and nothing is materialised (Max,
		// 2026-08-21: mark two selections as named and set the links between them, and that is all).
		if (Cur().IsKeyword(ibQueryKeyword::Link)) {
			// …AND IT TAKES ITS PLACE IN THE SEQUENCE (Max, 2026-09-04: *"the idea of a package is the
			// SEQUENCE"*, and a link *"answers with how many rows it removed"*). So the section is a
			// STATEMENT as well as a set of relations: it runs where it stands, after the selections
			// it reconciles, and answers from its own position.
			//
			// ⭐ ONE STATEMENT PER SECTION, NOT PER RELATION — and the text is what settles it. A
			// chain is written with the head said ONCE (`LINK Sales LEFT JOIN Plan ON … JOIN Stock
			// ON …`), so it occupies one place in the sequence and reads back as one. Numbering
			// statements per relation made the count depend on how many JOINs a section happened to
			// carry, which is not something a reader of the text can see.
			//
			// The statement therefore carries the index of the section's FIRST relation; the rest of
			// the section follows it in m_links, sharing its head. See ibQueryAstStatement::m_linkIndex.
			{
				const int firstLink = static_cast<int>(package.m_links.size());

				for (ibQueryPackageLink& link : ParsePackageLinks())
					package.m_links.push_back(std::move(link));

				if (static_cast<int>(package.m_links.size()) > firstLink) {
					ibQueryAstStatement statement;
					statement.m_linkIndex = firstLink;
					package.m_statements.push_back(std::move(statement));
				}
			}
		}
		// ⚠ …AND THE FORM IT REPLACED IS REFUSED OUT LOUD. `JOIN A AND B ON …` standing here was the
		// first spelling (recognised by position, no keyword); read on today it would parse as a
		// statement that begins with JOIN, and the message would be about a missing SELECT. A person
		// with such a text is told what to write instead.
		else if (Cur().IsKeyword(ibQueryKeyword::Join)  || Cur().IsKeyword(ibQueryKeyword::Inner)
		      || Cur().IsKeyword(ibQueryKeyword::Left)  || Cur().IsKeyword(ibQueryKeyword::Right)
		      || Cur().IsKeyword(ibQueryKeyword::Full)) {
			ThrowQueryException(Cur(), _("a link between named results is written as "
				"LINK <name> JOIN <name> ON <condition>"));
		}
		else {
			package.m_statements.push_back(ParseStatement());
		}
		if (!AcceptPunct(ibT(';')))
			break;
		if (Cur().IsEnd())
			break;      // trailing ';' after the last statement
	}

	if (!Cur().IsEnd())
		RefuseRest();

	return package;
}

ibQueryAstExprPtr ibQueryParser::ParseExpression(const ibString& exprText)
{
	ibQueryLexer lexer;
	m_toks = lexer.Tokenize(exprText);
	m_pos = 0;

	if (Cur().IsEnd())
		return nullptr;

	ibQueryAstExprPtr expr = ParsePredicate();

	if (!Cur().IsEnd())
		ThrowQueryException(Cur(), _("unexpected text after the expression"));

	return expr;
}

// THE KIND OF A JOIN — `[INNER|LEFT|RIGHT|FULL] JOIN`, the one ladder both readers of it climb.
// False when the next token starts no join at all, which is how a loop over joins ends.
bool ibQueryParser::ParseJoinKind(ibQueryJoinKindAst& kind)
{
	if      (AcceptKw(ibQueryKeyword::Inner)) {                                   ExpectKw(ibQueryKeyword::Join, ibT("JOIN")); kind = ibQueryJoinKindAst::Inner; }
	else if (AcceptKw(ibQueryKeyword::Left))  { AcceptKw(ibQueryKeyword::Outer); ExpectKw(ibQueryKeyword::Join, ibT("JOIN")); kind = ibQueryJoinKindAst::Left;  }
	else if (AcceptKw(ibQueryKeyword::Right)) { AcceptKw(ibQueryKeyword::Outer); ExpectKw(ibQueryKeyword::Join, ibT("JOIN")); kind = ibQueryJoinKindAst::Right; }
	else if (AcceptKw(ibQueryKeyword::Full))  { AcceptKw(ibQueryKeyword::Outer); ExpectKw(ibQueryKeyword::Join, ibT("JOIN")); kind = ibQueryJoinKindAst::Full;  }
	else if (AcceptKw(ibQueryKeyword::Join))  {                                                                               kind = ibQueryJoinKindAst::Inner; }
	else
		return false;
	return true;
}

// ⭐⭐ A PACKAGE-LEVEL LINK SECTION — `LINK <name> [<kind>] JOIN <name> ON <condition> [ … ]`.
//
// Every name is one a statement gave its result with `ONTO`; each condition is an ordinary
// expression over the two sides' fields. THE RELATION IS WRITTEN THE WAY THIS LANGUAGE WRITES EVERY
// OTHER RELATION — the same kinds, the same `ON`, and a chain when there are several sources to
// relate. That is the whole reason the word in front exists (Max, 2026-08-27, on reading the old
// form): `JOIN A AND B ON …` needed the `AND` only because both names stood after one JOIN, and a
// package link therefore looked like nothing else in the language.
//
// ⚠ THE CHAIN IS FLATTENED INTO PAIRS, and no shape is lost by it: the FINAL query's FROM tree is
// built by the lowering out of these pairs, placed until nothing else can be placed
// (ExecutePackage). What each pair says is "these two are related, thus" — which is all the placer
// asks. The head is carried as the left of every link in the chain, so a later condition may name
// any selection already in it.
std::vector<ibQueryPackageLink> ibQueryParser::ParsePackageLinks()
{
	std::vector<ibQueryPackageLink> links;

	ExpectKw(ibQueryKeyword::Link, ibT("LINK"));

	if (Cur().m_kind != ibQueryTokenKind::Ident)
		ThrowQueryException(Cur(), _("expected the name of a selection after LINK"));
	const ibString head = Next().m_text;

	for (;;) {
		ibQueryPackageLink link;
		link.m_left = head;
		if (!ParseJoinKind(link.m_kind)) {
			if (links.empty())
				ThrowQueryException(Cur(), _("expected JOIN after the first selection of a LINK"));
			break;
		}

		if (Cur().m_kind != ibQueryTokenKind::Ident)
			ThrowQueryException(Cur(), _("expected the name of a selection after JOIN"));
		link.m_right = Next().m_text;

		// The condition is optional in the AST — a link may be declared and not written yet, which is
		// what the constructor's empty row is — but in TEXT it has to be there: a package that says two
		// selections are related without saying how says nothing.
		ExpectKw(ibQueryKeyword::On, ibT("ON"));
		link.m_on = ParsePredicate();
		links.push_back(std::move(link));
	}

	return links;
}

// One statement of a package. DROP releases a temp table the package made earlier; LOCK holds values of
// tables; anything else is a SELECT (which may itself materialise INTO a temp table).
ibQueryAstStatement ibQueryParser::ParseStatement()
{
	ibQueryAstStatement statement;

	if (AcceptKw(ibQueryKeyword::Drop)) {
		if (Cur().m_kind != ibQueryTokenKind::Ident)
			ThrowQueryException(Cur(), _("expected a temporary-table name after DROP"));
		statement.m_dropTemp = Next().m_text;
		return statement;
	}

	if (AcceptKw(ibQueryKeyword::Lock)) {
		statement.m_lock = ParseLock();
		return statement;
	}

	statement.m_select = ParseSelectStatement();
	return statement;
}

// ⭐⭐ LOCK [SHARED] FROM <table> [AS a] { join } [WHERE predicate] — the package's fifth operator
// (ibQueryAstLock). It is read as a select's FROM and WHERE are, because it says the same things: which tables,
// how they meet, which rows. What it holds is the lowering's to work out of them.
std::shared_ptr<ibQueryAstLock> ibQueryParser::ParseLock()
{
	auto lock = std::make_shared<ibQueryAstLock>();
	lock->m_select = std::make_shared<ibQuerySelect>();
	ibQuerySelect& held = *lock->m_select;

	if (AcceptKw(ibQueryKeyword::Shared))
		lock->m_mode = ibQueryLockModeAst::Shared;

	// FROM before the tables, as a select names them: one word keeps one meaning, so ON stays a join's (Max,
	// 2026-11-26). A lock has no name: nothing lets it go but its query's end or its transaction's (Max, 2026-12-17).
	if (!AcceptKw(ibQueryKeyword::From))
		ThrowQueryException(Cur(), _("expected FROM before the tables a LOCK holds: LOCK [SHARED] FROM <table>"));

	held.m_from = ParseSource();
	ParseJoins(held);

	// A LOCK HOLDS TABLES OF THE BASE. A nested query or a table handed in is rows somebody already has —
	// there is nothing in the base for another session to be kept out of.
	const auto refuseRows = [this](const ibQuerySource& source) {
		if (source.m_subquery == nullptr && !source.m_parameter)
			return;
		ibQueryToken at;
		at.m_line = source.m_line;
		at.m_col  = source.m_col;
		ThrowQueryException(at, _("LOCK holds tables of the base: a nested query or a table handed in holds no rows of it"));
	};
	refuseRows(held.m_from);
	for (const ibQueryAstJoin& join : held.m_joins)
		refuseRows(join.m_source);

	if (AcceptKw(ibQueryKeyword::Where))
		held.m_where = ParsePredicate();

	return lock;
}

// One SELECT BODY up to HAVING (no ORDER / TOTALS) — a single branch of a (possible) UNION.
ibQuerySelectPtr ibQueryParser::ParseSelectCore()
{
	auto sel = std::make_shared<ibQuerySelect>();

	ExpectKw(ibQueryKeyword::Select, ibT("SELECT"));

	// SELECT ALLOWED — read what this user MAY read and skip the rest, instead of refusing the
	// whole query. First, so the modifiers read in the order the renderer writes them.
	if (AcceptKw(ibQueryKeyword::Allowed)) sel->m_allowed = true;

	// DISTINCT stands on either side of the count: `FIRST 10 DISTINCT`, as the renderer writes it, and `DISTINCT FIRST 10` -
	// the order other dialects have it in, refused as "unexpected text after the query" (2026-12-30).
	sel->m_distinct = AcceptKw(ibQueryKeyword::Distinct);

	// SELECT FIRST n — a positive integer literal row limit. ⭐ FIRST IS THE LANGUAGE'S WORD, TOP
	// another dialect's it reads as well (Max, 2026-12-17: the form an assistant keeps writing is the default — FIRST
	// stood in three modules of the demo, refused as "unexpected text after the query"). Contextual, not reserved, as
	// ROLE is: FIRST is the limit only when a number follows it, so a field named First stays a field.
	const bool first = Cur().m_kind == ibQueryTokenKind::Ident && Cur().m_text.IsSameAs(ibT("FIRST"), false)
		&& Peek().m_kind == ibQueryTokenKind::Number;
	if (first || AcceptKw(ibQueryKeyword::Top)) {
		if (first)
			++m_pos;
		const ibQueryToken& n = Cur();
		if (n.m_kind != ibQueryTokenKind::Number)
			ThrowQueryException(n, _("expected a number after TOP"));
		sel->m_top = n.m_literal.GetNumber().ToInt();
		if (sel->m_top <= 0)
			ThrowQueryException(n, ibString::Format(_("%s expects a positive row count"), first ? ibT("FIRST") : ibT("TOP")));
		++m_pos;
	}

	if (!sel->m_distinct)
		sel->m_distinct = AcceptKw(ibQueryKeyword::Distinct);
	ParseSelectList(*sel);

	// INTO <name> — materialise this result as a temp table under that name instead of
	// returning it. Later statements of the package select FROM the bare name.
	if (AcceptKw(ibQueryKeyword::Into)) {
		if (Cur().m_kind != ibQueryTokenKind::Ident)
			ThrowQueryException(Cur(), _("expected a temporary-table name after INTO"));
		sel->m_intoTemp = Next().m_text;
	}

	// ONTO <name> — name the result this statement hands back. Written where INTO is, because the two
	// answer the same question ("what becomes of this result") and a reader should meet them in one
	// place. They are mutually exclusive: INTO hands back no result, so naming it would name nothing.
	if (AcceptKw(ibQueryKeyword::Onto)) {
		if (Cur().m_kind != ibQueryTokenKind::Ident)
			ThrowQueryException(Cur(), _("expected a name after ONTO"));
		if (!sel->m_intoTemp.IsEmpty())
			ThrowQueryException(Cur(), _("INTO and ONTO cannot both be written: INTO puts the result in a temporary table and returns none, ONTO names the result it returns"));
		sel->m_ontoName = Next().m_text;
	}

	// FROM IS OPTIONAL. `SELECT 1` is a legitimate query: it returns one row carrying the value 1,
	// and it is how a constant, a parameter or a computed expression is asked for without touching a
	// table. Requiring a source made the constructor produce `FROM` over nothing while a query was
	// still being built — and made a whole legitimate shape of the language unwritable.
	//
	// The lowering answers a source-less select by evaluating the projections and handing back that
	// single row (ibQueryLowering::ExecuteImpl); a COLUMN in one is refused there, because there is
	// nothing to read it from.
	if (AcceptKw(ibQueryKeyword::From)) {
		sel->m_from = ParseSource();
		ParseJoins(*sel);
	}

	if (AcceptKw(ibQueryKeyword::Where))
		sel->m_where = ParsePredicate();

	if (AcceptKw(ibQueryKeyword::Group)) {
		ExpectKw(ibQueryKeyword::By, ibT("BY"));
		ParseGroupBy(*sel);
	}

	// ⚠ HAVING IS ITS OWN CLAUSE, not a tail of GROUP BY. Nested inside it, `SELECT … FROM …
	// HAVING SUM(x) = &v` — no grouping — died as "unexpected text after the query", pointing at a
	// keyword the reader can plainly see.
	//
	// And it is not a corner: with no GROUP BY the WHOLE RESULT IS ONE GROUP, which is exactly what
	// `TOTALS … BY OVERALL` says in the other clause. The constructor produces this shape by itself
	// now — a condition over a folded value MOVES here from WHERE — so a parser that could not read
	// it made the window generate text its own engine refused.
	if (AcceptKw(ibQueryKeyword::Having))
		sel->m_having = ParsePredicate();

	return sel;
}

// A full SELECT statement: the first branch, any UNION [ALL] branches (stacked vertically), then the
// trailing ORDER BY / TOTALS that apply to the WHOLE result. Re-entered for a subquery `( SELECT … )`.
ibQuerySelectPtr ibQueryParser::ParseSelectStatement()
{
	ibQuerySelectPtr sel = ParseSelectCore();

	while (AcceptKw(ibQueryKeyword::Union)) {
		const bool all = AcceptKw(ibQueryKeyword::All);   // UNION ALL keeps duplicates; plain UNION dedupes
		ibQuerySelectPtr branch = ParseSelectCore();
		branch->m_unionAll = all;
		sel->m_unions.push_back(branch);
	}

	if (AcceptKw(ibQueryKeyword::Order)) {
		const ibQueryToken& at = Cur();
		ExpectKw(ibQueryKeyword::By, ibT("BY"));
		ParseOrderBy(*sel);

		// ⭐ AND A TEMPORARY TABLE HAS NO ORDER EITHER — the twin of the TOTALS refusal below, and the
		// same reason underneath it (Max): what is materialised under a name is ROWS, and the
		// statements that read it afterwards select from a table. A table has no order to remember, so
		// an ORDER BY written here sorts something on its way into storage and is forgotten in the
		// same breath. Refusing beats sorting for nothing and letting the author believe otherwise.
		// Under TOP n the order is not kept either, but it picks WHICH rows go in — the latest run, the
		// last price — so it is no longer for nothing.
		if (!sel->m_intoTemp.IsEmpty() && sel->m_top == 0)
			ThrowQueryException(at, _("ORDER BY cannot be written with INTO: a temporary table keeps rows, not an order"));
	}

	if (AcceptKw(ibQueryKeyword::Totals)) {
		const ibQueryToken& at = Cur();
		ParseTotals(*sel);

		// A TEMPORARY TABLE IS A FLAT TABLE, and TOTALS produces a TREE. There is nowhere for the
		// subtotal levels to go: what is materialised under a name is rows, and the statements that
		// read it afterwards select from a table, not from a hierarchy. Saying so here — rather than
		// dropping the levels quietly on the way in — is the difference between a refusal and a
		// query that returns something the author did not ask for.
		if (!sel->m_intoTemp.IsEmpty())
			ThrowQueryException(at, _("TOTALS cannot be written with INTO: a temporary table is a flat table, "
			           "and TOTALS yields a tree"));
	}

	// INDEX BY … — the columns the temp table this statement makes is indexed by.
	if (AcceptKw(ibQueryKeyword::Index)) {
		const ibQueryToken& at = Cur();
		ExpectKw(ibQueryKeyword::By, ibT("BY after INDEX"));
		do {
			auto column = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
			column->m_line = Cur().m_line; column->m_col = Cur().m_col;
			column->m_path = ParseDottedName();
			sel->m_indexBy.push_back(column);
		} while (AcceptPunct(ibT(',')));

		// AN INDEX ON NOTHING IS NOTHING. Without INTO there is no table being made, so the clause
		// could only describe a table that does not exist — a silent no-op, and the loudest kind of
		// wrong in a query somebody wrote for speed.
		if (sel->m_intoTemp.IsEmpty())
			ThrowQueryException(at, _("INDEX BY needs INTO: only a temporary table this statement makes can be indexed"));
	}

	// ⭐ A TABLE HANDED IN IS A TABLE LIKE ANY OTHER — `FROM &Goods` reads a value table given as a parameter,
	// in a temporary table's statement or in an ordinary select alike; `FROM Goods`, with no ampersand, reads
	// the temporary table of that name, made earlier in the package or held by the temporary tables manager.
	// The ampersand says where the rows come from, as it does for any other value (Max, 2026-09-28). It used
	// to be refused outside `INTO`, so that a value table read by several statements was put away once;
	// that stays the author's choice to make, and the text still says it: `SELECT * INTO Goods FROM &Goods`.

	return sel;
}

//////////////////////////////////////////////////////////////////////
// SELECT list
//////////////////////////////////////////////////////////////////////

void ibQueryParser::ParseSelectList(ibQuerySelect& sel)
{
	if (Cur().IsOp(ibT("*"))) {
		++m_pos;
		sel.m_selectAll = true;
		return;
	}
	do {
		sel.m_projections.push_back(ParseProjection());
	} while (AcceptPunct(ibT(',')));
}

ibQueryProjection ibQueryParser::ParseProjection()
{
	ibQueryProjection p;
	// ⭐ `T.*` — EVERY FIELD OF ONE SOURCE, in its order: the star over the source its path names, written out by the
	// lowering once the sources are bound (WithStarsSpelled). It keeps the one side of a JOIN a bare `*` cannot
	// (#707). One name before the dot — the alias, or the last word of an unaliased name — and nothing after the
	// star: it names no field of its own to give a role or an alias.
	if (Cur().m_kind == ibQueryTokenKind::Ident && Peek().IsPunct(ibT('.'))
	    && m_pos + 2 < m_toks.size() && m_toks[m_pos + 2].IsOp(ibT("*"))) {
		p.m_star = true;
		p.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		p.m_expr->m_line = Cur().m_line;
		p.m_expr->m_col  = Cur().m_col;
		p.m_expr->m_path = { Next().m_text };
		m_pos += 2;   // the dot and the star
		return p;
	}
	// A PROJECTION IS AN EXPRESSION — the AST has always said so and the renderer has always written
	// one, so the parser reading only up to arithmetic was a hole in the ROUND TRIP: the constructor
	// could produce `SELECT DeletionMark IS NULL` (its expression editor writes any expression into
	// a field) and then fail to read its own text back. A boolean-valued column is an ordinary thing
	// to select, and what cannot be EXECUTED is still refused — by the lowering, in its own words,
	// which is the layer whose job that is.
	//
	// ⚠⚠ AND AN AGGREGATE IS AN EXPRESSION TOO. This used to branch — an aggregate keyword went
	// straight to ParseAggregate — which read the CALL and stopped, so `SUM(Qty) / COUNT(*) * 1.2`
	// died as "unexpected text after the query" at the slash. A ratio of two folds is one of the
	// most ordinary things a report asks for, and the language could not say it.
	//
	// The branch was never needed: ParsePrimary already routes an aggregate keyword to
	// ParseAggregate, so the ordinary expression grammar reads `SUM(x)` and `SUM(x)/COUNT(y)` alike.
	// A special case for "starts with" is almost always a parser deciding a shape by its first token
	// instead of parsing it.
	p.m_expr = ParsePredicate();

	// ⭐⭐ `ROLE <word>` — WHAT THE FIELD IS IN A BALANCE, between the expression and its name (Max, 2026-09-29:
	// `field1 ROLE <word> AS Field1`). Optional: unsaid, the field is what its source says. Contextual, not
	// reserved — `ROLE` is this only when one of the five words follows it, so a field named `Role` stays a
	// name, with or without AS.
	if (Cur().m_kind == ibQueryTokenKind::Ident && Cur().m_text.IsSameAs(ibT("ROLE"), false)) {
		const ibQueryToken& word = Peek();
		if (word.m_kind == ibQueryTokenKind::Ident || word.m_kind == ibQueryTokenKind::Keyword)
			for (const ibBalanceRole role : { ibBalanceRole::None, ibBalanceRole::Moment, ibBalanceRole::Dimension,
			                                  ibBalanceRole::Opening, ibBalanceRole::Closing })
				if (word.m_text.IsSameAs(ibBalanceRoleWord(role), false)) {   // the words the renderer writes
					Next();
					Next();
					p.m_roleSaid = true;
					p.m_role     = role;
					// `PERIOD <n>` — its seniority, a whole number from 1, counted before any order a source gives
					// its own periods (ibSourcePeriodRank); left out, the field keeps the order it had.
					if (role == ibBalanceRole::Moment && Cur().m_kind == ibQueryTokenKind::Number) {
						long rank = 0;
						if (!Cur().m_text.ToLong(&rank) || rank < 1 || rank >= ibSourcePeriodRank(0))
							ThrowQueryException(Cur(), _("ROLE PERIOD takes a whole number from 1 to 999: which period is compared first"));
						p.m_periodRank = static_cast<int>(rank);
						Next();
					}
					break;
				}
	}

	// AS alias, or an implicit bare-identifier alias (SELECT Code c)
	//
	// ⭐ AFTER AN EXPLICIT `AS`, A KEYWORD IS A NAME — the same rule the dotted path already lives by
	// (`Document.Order`: after the dot, a word is a name whatever the table says). `AS` makes the
	// alias MANDATORY, so whatever follows it is being used as one, and there is nothing for the
	// word to be ambiguous with.
	//
	// Written the day `ROWS` joined the keyword table and `SELECT COUNT(*) AS rows` stopped parsing —
	// but the class is older and wider: `AS order`, `AS group`, `AS value`, `AS index` all failed the
	// same way, and every future keyword would silently claim another name people already use.
	//
	// WITHOUT the `AS` the rule cannot hold: the alias is optional there, so a keyword after the
	// expression is the NEXT CLAUSE (`SELECT Code FROM …`), and reading it as a name would swallow it.
	if (AcceptKw(ibQueryKeyword::As)) {
		if (Cur().m_kind != ibQueryTokenKind::Ident && Cur().m_kind != ibQueryTokenKind::Keyword)
			ThrowQueryException(Cur(), _("expected an alias name after AS"));
		p.m_alias = Next().m_text;
	}
	else if (Cur().m_kind == ibQueryTokenKind::Ident) {
		p.m_alias = Next().m_text;
	}
	return p;
}

//////////////////////////////////////////////////////////////////////
// FROM / JOIN sources
//////////////////////////////////////////////////////////////////////

ibQuerySource ibQueryParser::ParseSource()
{
	ibQuerySource s;

	// Taken before anything is consumed, so a source that turns out not to exist can be pointed at
	// where the author wrote it (see ibQuerySource::m_line).
	s.m_line = Cur().m_line;
	s.m_col  = Cur().m_col;

	// subquery source: FROM ( SELECT … ) [AS] alias
	if (Cur().IsPunct(ibT('(')) && Peek().IsKeyword(ibQueryKeyword::Select)) {
		const ibQueryToken& at = Cur();
		++m_pos;                                   // '('
		s.m_subquery = ParseSelectStatement();
		ExpectPunct(ibT(')'), ibT("')' after a subquery"));
		// A NESTED QUERY IS NOT A STATEMENT. INTO materialises a package's temp table — inside a source
		// it is a silent no-op, and a silent no-op in a query someone wrote deliberately is worse than
		// a refusal.
		if (!s.m_subquery->m_intoTemp.IsEmpty())
			ThrowQueryException(at, _("INTO belongs to a statement of a query package, not to a nested table"));
		// ⭐ AND NEITHER TOTALS NOR ORDER BY BELONG TO A NESTED TABLE (Max). Totals are how a RESULT
		// is presented — a nested table is not a result, it is a source. An order inside a derived
		// table is promised by nothing in SQL and read by nobody; worse, writing one used to keep the
		// whole query in memory, because the subquery then could not collapse into its parent
		// (queryRewrite, rule 2) and its source stayed a RAM-computed wrapper.
		if (s.m_subquery->m_hasTotals)
			ThrowQueryException(at, _("TOTALS belongs to a statement's result, not to a nested table"));
		if (!s.m_subquery->m_orderBy.empty())
			ThrowQueryException(at, _("ORDER BY belongs to a statement, not to a nested table"));
	}
	// A TABLE HANDED IN: `FROM &Goods`. The `&` is the same mark a value parameter carries, and it
	// says the same thing — this came from outside the query. Said at the point of use, so a reader
	// never has to know which registry a bare name would have been looked up in.
	else if (Cur().m_kind == ibQueryTokenKind::Param) {
		s.m_parameter = true;
		s.m_name.push_back(Next().m_text);
	}
	else {
		s.m_name = ParseDottedName();

		// optional source-call args — `Balance(&Period, Warehouse = &Store)`: the arguments a virtual
		// table is built from (its as-of moment, its condition), handed to CreateQueryable.
		//
		// ⚠ A FULL EXPRESSION PER ARGUMENT, not a primary. An argument is not always a bare `&name`:
		// a moment can be computed (`BegOfMonth(&Date)`) and a CONDITION is a predicate
		// (`Warehouse = &Store AND Item = &Item`). Reading only a primary swallowed the first token
		// and then demanded `)` — `SliceLast(Resource2 = &Resource2)` failed at the `=`, complaining
		// about a bracket, which points at the wrong end of the problem entirely.
		//
		// The comma stays the separator: it is not an operator in this language, so the expression
		// parser stops at it on its own.
		if (AcceptPunct(ibT('('))) {
			if (!Cur().IsPunct(ibT(')'))) {
				// AN OMITTED ARGUMENT KEEPS ITS PLACE — `Balance(, Warehouse = &W)` means "no moment,
				// this condition", and `Turnovers(&From, &To, , Warehouse = &W)` skips only the
				// periodicity. The arguments are positional, so a missing one has to be written as
				// nothing between commas; reading it as absent would shift every later argument into
				// the wrong slot.
				do {
					if (Cur().IsPunct(ibT(',')) || Cur().IsPunct(ibT(')')))
						s.m_args.push_back(nullptr);
					else
						s.m_args.push_back(ParsePredicate());
				} while (AcceptPunct(ibT(',')));
			}
			ExpectPunct(ibT(')'), ibT("')' after the source arguments"));
		}
	}

	if (AcceptKw(ibQueryKeyword::As)) {
		if (Cur().m_kind != ibQueryTokenKind::Ident)
			ThrowQueryException(Cur(), _("expected an alias name after AS"));
		s.m_alias = Next().m_text;
	}
	else if (Cur().m_kind == ibQueryTokenKind::Ident) {
		s.m_alias = Next().m_text;
	}
	return s;
}

void ibQueryParser::ParseJoins(ibQuerySelect& sel)
{
	for (;;) {
		// ⭐⭐ A COMMA IS THE PRODUCT — `FROM A, B`, the oldest way there is of saying "both tables,
		// nothing said about how they meet". It parses to a join with NO condition, which is exactly
		// what the lowering already reads as a cross join.
		//
		// It exists so that JOIN never has to mean it. Written as `JOIN B` with nothing after it, "no
		// link" and "a link somebody stopped writing" are the same text, and the reader cannot tell
		// them apart — which is why a bare JOIN is refused below. The comma says the first out loud;
		// JOIN then always carries its ON.
		if (Cur().IsPunct(ibT(','))) {
			++m_pos;
			ibQueryAstJoin product;
			product.m_kind = ibQueryJoinKindAst::Inner;
			product.m_source = ParseSource();
			sel.m_joins.push_back(std::move(product));
			continue;
		}

		ibQueryJoinKindAst kind;
		if (!ParseJoinKind(kind))
			break;

		ibQueryAstJoin j;
		j.m_kind = kind;
		j.m_source = ParseSource();
		// ⭐⭐ A JOIN MAY HOLD JOINS OF ITS OWN — the standard's joined table on the right of a join, `A JOIN B LEFT JOIN C
		// ON B.Ref = C.Item ON A.Item = B.Ref`: the inner joins say their ON first, the outer one last. It was refused as
		// "expected ON" at the second JOIN, and queries carried over from other systems say it (#779). The inner joins are
		// read here as B's group and laid in the row after B (below).
		ibQuerySelect group;
		ParseJoins(group);
		const ibQueryToken outerOn = Cur();
		// ⚠ AND A JOIN ALWAYS CARRIES ITS CONDITION. `JOIN B` with nothing after it reads as a
		// sentence somebody stopped writing, and it used to be accepted — silently meaning the
		// product, which the comma above now says properly. Whoever wants every combination writes
		// the comma, or `ON TRUE`; whoever forgot the keys is told, here, at the position of the
		// table they forgot them on.
		ExpectKw(ibQueryKeyword::On, ibT("ON after JOIN (use a comma for every combination of rows)"));
		j.m_on = ParsePredicate();
		if (!group.m_joins.empty()) {
			// ⭐ THE GROUP IN THE ROW MEANS WHAT IT MEANT IN BRACKETS, or it is not laid there. Under an INNER join whose ON
			// reads no table of the group but B, the rows of A and B that meet are the same either way, and the group joins
			// to each of them the same. Under a LEFT one, a row of A that meets no B has the whole group empty: in the row,
			// each LEFT join of the group then has to refuse a row whose tables before it are empty — an ON comparing a
			// field of one of them does. An INNER join in a group under a LEFT one drops a B the row could not drop, and a
			// group under RIGHT or FULL keeps rows the row would not — those are refused, with the form that says them.
			std::vector<ibString> before{ ibQuerySourceName(j.m_source) };   // the group's tables, B first
			std::vector<ibString> nested;                                       // …and those after B
			bool inRow = j.m_kind == ibQueryJoinKindAst::Inner || j.m_kind == ibQueryJoinKindAst::Left;
			for (const ibQueryAstJoin& inner : group.m_joins) {
				const bool keeps = j.m_kind == ibQueryJoinKindAst::Inner
					? inner.m_kind == ibQueryJoinKindAst::Inner || inner.m_kind == ibQueryJoinKindAst::Left
					: inner.m_kind == ibQueryJoinKindAst::Left && inner.m_on && RefusesTheNullOf(*inner.m_on, before);
				inRow = inRow && keeps;
				before.push_back(ibQuerySourceName(inner.m_source));
				nested.push_back(before.back());
			}
			if (!inRow || (j.m_on && ReadsAnyOf(*j.m_on, nested)))
				ThrowQueryException(outerOn, _("a join nested in another is read as a row of joins under an INNER JOIN "
					"whose ON reads none of the nested tables but the first, or under a LEFT JOIN whose nested joins are "
					"LEFT and each compares a field of a table before it; any other nesting is written as a nested query: "
					"JOIN (SELECT ... FROM B ... JOIN C ON ...) AS X ON ..."));
			sel.m_joins.push_back(std::move(j));
			for (ibQueryAstJoin& inner : group.m_joins)
				sel.m_joins.push_back(std::move(inner));
			continue;
		}
		sel.m_joins.push_back(std::move(j));
	}
}

// GROUP BY field, … | GROUP BY GROUPING SETS ((field, …), (field), ()). A key is an expression: `GROUP BY Price * Qty` is what
// the renderer writes for a computed one. The two words are read by their place, as a call is: neither is taken from an
// application's fields.
void ibQueryParser::ParseGroupBy(ibQuerySelect& sel)
{
	const bool severalSets = Cur().m_kind == ibQueryTokenKind::Ident && Cur().m_text.IsSameAs(ibQueryScalarFnText(ibQueryScalarFn::Grouping), false)
		&& Peek().m_kind == ibQueryTokenKind::Ident && Peek().m_text.IsSameAs(ibT("SETS"), false);
	if (!severalSets) {
		do { sel.m_groupBy.push_back(ParseAddSub()); } while (AcceptPunct(ibT(',')));
		return;
	}

	m_pos += 2;
	ExpectPunct(ibT('('), ibT("'(' after GROUPING SETS"));
	do {
		std::vector<size_t> set;
		ExpectPunct(ibT('('), ibT("'(' of a set: GROUPING SETS ((Item, Warehouse), (Item), ())"));
		if (!Cur().IsPunct(ibT(')')))
			do {
				const ibQueryAstExprPtr key = ParseAddSub();
				const ibString written = ibRenderQueryExpr(*key);
				const size_t at = static_cast<size_t>(std::find_if(sel.m_groupBy.begin(), sel.m_groupBy.end(), [&written](const ibQueryAstExprPtr& known) {
					return ibRenderQueryExpr(*known).IsSameAs(written, false); }) - sel.m_groupBy.begin());
				if (at == sel.m_groupBy.size())
					sel.m_groupBy.push_back(key);
				if (std::find(set.begin(), set.end(), at) == set.end())
					set.push_back(at);
			} while (AcceptPunct(ibT(',')));
		ExpectPunct(ibT(')'), ibT("')' closing a set"));
		sel.m_groupingSets.push_back(std::move(set));
	} while (AcceptPunct(ibT(',')));
	ExpectPunct(ibT(')'), ibT("')' closing GROUPING SETS"));
}

void ibQueryParser::ParseOrderBy(ibQuerySelect& sel)
{
	do {
		ibQueryOrderItem it;

		// ⭐ SORTING BY AN EXPRESSION — `ORDER BY CASE WHEN … END`, `ORDER BY Price * Qty`,
		// `ORDER BY ISNULL(Weight, 0)`. The tier below has carried this the whole time (the lowering's
		// OrderByExpr, "a CASE / arithmetic: sort by a condition"), and only the parser refused it,
		// with "unexpected text after the query" pointing at the word CASE — the engine disagreeing
		// with itself about what the language is (measured 2026-09-03).
		//
		// ⚠ AND A KEYWORD HERE IS STILL A NAME, which is why this is not simply ParsePredicate(). An
		// attribute called `Order`, `Value`, `Count` or `Group` must keep sorting the way it always
		// has — so only the words that can BEGIN AN EXPRESSION and could not be a bare name in this
		// position take the expression road: CASE, ISNULL, an aggregate call, and anything opening
		// with a bracket, a literal or a &parameter. Everything else is read as the dotted name it
		// has always been.
		const ibQueryToken& tk = Cur();
		const bool startsExpression =
			   (tk.m_kind == ibQueryTokenKind::Keyword
			     && (tk.m_keyword == ibQueryKeyword::Case
			      || tk.m_keyword == ibQueryKeyword::IsNull
			      || ibIsAggregateKeyword(tk.m_keyword)))
			|| tk.m_kind == ibQueryTokenKind::Number
			|| tk.m_kind == ibQueryTokenKind::String
			|| tk.m_kind == ibQueryTokenKind::Date
			|| tk.m_kind == ibQueryTokenKind::Param
			// A LEADING SIGN starts an expression too — `ORDER BY -Total` is "biggest first" written
			// the short way, and it reads as a name only until the minus is accounted for.
			|| (tk.m_kind == ibQueryTokenKind::Op && (tk.m_text == ibT("-") || tk.m_text == ibT("+")))
			|| (tk.m_kind == ibQueryTokenKind::Punct && tk.m_text == ibT("("))
			// ⚠ …AND A WORD WITH A BRACKET BEHIND IT IS A CALL — `ORDER BY YEAR(Date)`,
			// `CAST(x AS Number)`, `VALUE(Enum.Kind.Retail)`. No attribute name is ever followed by `(`,
			// so the bracket settles what the word alone could not. Read as a name, the word came back
			// as a column and the `(` as "unexpected text after the query" — for text the renderer
			// itself writes, so the constructor broke its own query on the way back (2026-09-28).
			|| ((tk.m_kind == ibQueryTokenKind::Ident || tk.m_kind == ibQueryTokenKind::Keyword)
			    && Peek().IsPunct(ibT('(')));

		if (startsExpression) {
			it.m_expr = ParsePredicate();
		}
		else {
			it.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
			it.m_expr->m_line = tk.m_line; it.m_expr->m_col = tk.m_col;
			// ⚠ IN AN ORDER BY ITEM, A KEYWORD IS A NAME — the same rule that already holds after a `.`,
			// one position earlier. An application naming an attribute `Order`, `Value`, `Count` or
			// `Group` does not consult our keyword table first. Before this, an enumeration's own
			// `Order` attribute made `ORDER BY Order` a syntax error, and the list that asked simply
			// came back empty.
			it.m_expr->m_path = ParseDottedName(/*firstMayBeKeyword*/true);

			// ⭐⭐ …AND AN OPERATOR BEHIND THE NAME MEANS IT WAS AN EXPRESSION ALL ALONG.
			// `ORDER BY Price * Qty` begins with a name, so the test above sends it down the name
			// road — and the road used to end at the `*`, taking the whole query with it
			// ("unexpected text after the query", pointing three words past the problem).
			//
			// The name just read IS the left operand, so the arithmetic levels are re-entered with
			// it in hand. Deciding by the FIRST TOKEN was the mistake: the first token of an
			// expression and the first token of a name are the same token.
			if (Cur().IsOp(ibT("*")) || Cur().IsOp(ibT("/")) || Cur().IsOp(ibT("%")))
				it.m_expr = ParseMulDivFrom(it.m_expr);

			if (Cur().IsOp(ibT("+")) || Cur().IsOp(ibT("-")))
				it.m_expr = ParseAddSubFrom(it.m_expr);
		}
		if (AcceptKw(ibQueryKeyword::Desc))      it.m_ascending = false;
		else if (AcceptKw(ibQueryKeyword::Asc))  it.m_ascending = true;
		sel.m_orderBy.push_back(std::move(it));
	} while (AcceptPunct(ibT(',')));
}

// ONE FIELD OF A TOTALS LEVEL — the field itself and how it is READ. Its own function because the
// QUERY CONSTRUCTOR edits a level's fields as text and must read them back exactly as the language
// does: a form that parsed "the column part" with its own code would accept what the language
// refuses, and — as it did — silently drop what it did not know how to read.
ibQueryTotalField ibQueryParser::ParseTotalField()
{
	ibQueryTotalField f;
	f.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
	f.m_expr->m_line = Cur().m_line; f.m_expr->m_col = Cur().m_col;
	// ⭐⭐ A FIELD MAY BE CALLED AFTER A KEYWORD, and here that is not ambiguity — it is an ATTRIBUTE
	// NAME. A constant's attribute is literally `Value`, and `VALUE` is a keyword of this language
	// (the `value()` metaobject constant), so `BY Value` died as "expected a name" while
	// `SELECT Constant1.Value` parsed — after a dot a keyword is already read as a name (Max,
	// 2026-08-27, screenshot).
	//
	// ⚠ EXCEPT THE WORDS THAT ARE SERVICE WORDS *HERE*. `Hierarchy`, `Elements`, `Periods` modify
	// the field that precedes them, `Split` / `Onto` / `As` / `Overall` structure the clause: read as
	// names they would silently change what an existing query means. Everything else is just a word
	// somebody named a column with.
	const ibQueryKeyword ahead = Cur().m_kind == ibQueryTokenKind::Keyword ? Cur().m_keyword : ibQueryKeyword::None;
	const bool serviceHere = ahead == ibQueryKeyword::Hierarchy || ahead == ibQueryKeyword::HierarchyOnly
	                      || ahead == ibQueryKeyword::Elements  || ahead == ibQueryKeyword::Periods
	                      || ahead == ibQueryKeyword::Split     || ahead == ibQueryKeyword::Onto
	                      || ahead == ibQueryKeyword::As        || ahead == ibQueryKeyword::Overall;
	f.m_expr->m_path = ParseDottedName(/*firstMayBeKeyword*/ !serviceHere);
	// The unfold is the FIELD's — a level may unfold one of its fields through a hierarchy and take
	// the next one flat.
	if (AcceptKw(ibQueryKeyword::HierarchyOnly))     f.m_unfold = ibQueryDimUnfold::HierarchyOnly;
	else if (AcceptKw(ibQueryKeyword::Hierarchy))    f.m_unfold = ibQueryDimUnfold::Hierarchy;
	else if (AcceptKw(ibQueryKeyword::Elements))     f.m_unfold = ibQueryDimUnfold::Elements;
	// …and PERIODS is read in the same place, for the same reason: it says how the field is READ.
	// `BY Period PERIODS(Month, &From, &To)` — the unit is a bare word (the vocabulary belongs to the
	// lowering, which already reads it for a register's Turnovers), and the two bounds are optional.
	else if (AcceptKw(ibQueryKeyword::Periods)) {
		ExpectPunct(ibT('('), ibT("'(' after PERIODS"));
		auto periods = std::make_shared<ibQueryTotalPeriods>();
		if (Cur().m_kind != ibQueryTokenKind::Ident && Cur().m_kind != ibQueryTokenKind::Keyword)
			ThrowQueryException(Cur(), _("expected the period unit (Day / Month / Quarter / Year ...) in PERIODS"));
		periods->m_unit = Next().m_text;
		// The bounds, when written. Either may be left out — an empty slot reads as "from the data",
		// the same way an omitted argument does in a virtual-table call.
		if (AcceptPunct(ibT(','))) {
			if (!Cur().IsPunct(ibT(',')) && !Cur().IsPunct(ibT(')')))
				periods->m_from = ParseAddSub();
			if (AcceptPunct(ibT(',')) && !Cur().IsPunct(ibT(')')))
				periods->m_to = ParseAddSub();
		}
		ExpectPunct(ibT(')'), ibT("')' after the arguments of PERIODS"));
		f.m_periods = std::move(periods);
	}
	return f;
}

// The same thing from a piece of TEXT — the constructor's cell, one field per call. Same lexer, same
// parser, same refusals; nothing about a level field is spelled twice.
ibQueryTotalField ibQueryParser::ParseTotalsField(const ibString& fieldText)
{
	ibQueryLexer lexer;
	m_toks = lexer.Tokenize(fieldText);
	m_pos  = 0;

	ibQueryTotalField f = ParseTotalField();
	if (!Cur().IsEnd())
		ThrowQueryException(Cur(), _("unexpected text after the level field"));
	return f;
}

ibQueryTotalAggregate ibQueryParser::ParseTotalsFigure(const ibString& figureText)
{
	ibQueryLexer lexer;
	m_toks = lexer.Tokenize(figureText);
	m_pos  = 0;

	ibQueryTotalAggregate figure = ParseTotalFigure();
	if (!Cur().IsEnd())
		ThrowQueryException(Cur(), _("unexpected text after the expression"));
	return figure;
}

ibQueryTotalAggregate ibQueryParser::ParseTotalFigure()
{
	// ⭐⭐ A FIGURE IS AN EXPRESSION OVER FOLDS — `SUM(Qty)`, and as well `SUM(Accrued) - SUM(Deducted)` or
	// `100 * SUM(Margin) / SUM(Revenue)`. The shape used to be decided by the first token: the call was
	// read, and the minus after it came back as "expected BY in TOTALS" — the hole SELECT had
	// (ParseProjection), in the clause a report's resources are written into (2026-10-30). The arithmetic
	// between the calls is worked out at every node after the fold (ApplyDerivedAggregates). A figure is a
	// number, so it is read at the arithmetic level.
	const ibQueryToken at = Cur();
	ibQueryTotalAggregate figure;
	{
		struct Restore { bool& m_flag; ~Restore() { m_flag = false; } } restore{ m_overNamesArea };
		m_overNamesArea = true;   // OVER here names a level (ParseArea)
		figure.m_expr = ParseAddSub();
	}
	if (!ibQueryMentionsAggregate(figure.m_expr))
		ThrowQueryException(at, _("expected an aggregate function (SUM/COUNT/MIN/MAX/AVG) or BY in TOTALS"));
	if (Cur().IsKeyword(ibQueryKeyword::Over))   // …after a number, a field: what it stands after computes nothing
		ThrowQueryException(Cur(), _("OVER in TOTALS is written after a call, or after the brackets round several: (SUM(a) - SUM(b)) OVER Level"));
	// ⭐ ONE AREA OF EVERY CALL IS THE FIGURE'S OWN — what the windows show as "Computed over" and the render writes after the
	// brackets. Calls of different areas keep each its own.
	std::vector<ibQueryAstExprPtr> calls;
	ibQueryForEachCall(figure.m_expr, [&calls](const ibQueryAstExprPtr& call) { calls.push_back(call); });
	if (!calls.empty() && std::all_of(calls.begin(), calls.end(),
			[&calls](const ibQueryAstExprPtr& call) { return call->m_scope.IsSameAs(calls.front()->m_scope, false); })) {
		figure.m_scope = calls.front()->m_scope;
		for (const ibQueryAstExprPtr& call : calls)
			call->m_scope.clear();
	}
	return figure;
}

void ibQueryParser::ParseTotals(ibQuerySelect& sel)
{
	// TOTALS [aggregate {',' aggregate}] BY totalDim {',' totalDim}
	// The aggregate list is OPTIONAL — "TOTALS BY dim" is a pure grouping / hierarchy
	// with no rolled aggregate (a dynamic list grouped by a field). If BY follows
	// TOTALS immediately, there are no aggregates.
	sel.m_hasTotals = true;

	if (!AcceptKw(ibQueryKeyword::By)) {
		do {
			ibQueryTotalAggregate resource = ParseTotalFigure();
			// [AS] alias — the name the FIGURE answers to, written exactly where a level writes its
			// own (see the BY loop below): after the thing it names, with AS optional. One rule for
			// both halves of a TOTALS, because both are columns of the same result.
			if (AcceptKw(ibQueryKeyword::As)) {
				if (Cur().m_kind != ibQueryTokenKind::Ident)
					ThrowQueryException(Cur(), _("expected an alias name after AS"));
				resource.m_alias = Next().m_text;
			}
			else if (Cur().m_kind == ibQueryTokenKind::Ident) {
				resource.m_alias = Next().m_text;
			}
			sel.m_totalsAggregates.push_back(std::move(resource));
		} while (AcceptPunct(ibT(',')));

		ExpectKw(ibQueryKeyword::By, ibT("BY in TOTALS"));
	}

	// OVERALL — the level above every dimension, and the only one that names no column. It is read
	// where it is WRITTEN (first in the BY list), and it is not a dimension: it takes no unfold and
	// no alias, because there is nothing to unfold and one row cannot need telling apart.
	if (AcceptKw(ibQueryKeyword::Overall)) {
		sel.m_totalsOverall = true;
		// `BY OVERALL` alone is a whole totals query — one row over everything. The comma is what
		// says dimensions follow — and so does SPLIT, which opens a node of its own and needs no comma
		// before it: `BY OVERALL SPLIT ByItem BY Item` is what the renderer writes for a report whose
		// only node hangs off the grand total, and this line used to stop at OVERALL and refuse the rest.
		if (!AcceptPunct(ibT(',')) && !Cur().IsKeyword(ibQueryKeyword::Split))
			return;
	}

	// ⭐⭐ WHERE THE LADDER FORKS. `SPLIT` between two levels says the second one does not continue
	// the first — it opens a branch that folds the same rows its own way. The comma keeps its old
	// meaning exactly (one level after another), so every query written before this parses as it did.
	//
	// The branch's NAME is written where a statement writes one, at the end of what it names:
	// `SPLIT Item, Characteristic ONTO ByItem`. It lands on the level that OPENED the branch, which
	// is where the rest of the engine looks for it — and the head is remembered here rather than
	// searched for backwards later.
	// ⭐⭐ WHICH NODE THE LEVELS ARE LANDING ON. Null = the HIDDEN node every report has, whose levels
	// are `m_totalsBy`; a `SPLIT` opens a visible one and everything after it hangs on that until the
	// next `SPLIT`. One pointer, moved as the text is read forwards — which is exactly how the text
	// says it.
	// ⚠ AN INDEX, NOT A POINTER: opening the next node grows the vector, and a pointer taken into it
	// before that would be left dangling by the reallocation.
	int    nodeAt = ibNOT_FOUND;                   // ibNOT_FOUND = the hidden node
	bool   more = false;                           // …a comma continues the ladder, SPLIT opens a node

	// ⭐⭐ `SPLIT <name> BY <levels>` — the node is NAMED WHERE IT IS OPENED, and then its groupings
	// follow. Written the other way round (`SPLIT <levels> ONTO <name>`) a reader had to reach the
	// end of the ladder to learn whose block they had been reading, and a node with nothing on it yet
	// — a legitimate state while a query is being built — had nowhere to carry a name at all.
	//
	// ⚠ THE NAME IS OPTIONAL, and `BY` is what says it was left out: `SPLIT BY Characteristic` opens
	// a node nobody named. Nothing has to be guessed from what a word looks like — a keyword cannot
	// be a name here, so the two forms are told apart by the token that follows the word.
	//
	// An unnamed node folds exactly like a named one; it is simply read BY POSITION, which is all a
	// reader can ask of something with nothing to call it.
	const auto openNode = [this, &sel, &nodeAt]() {
		ibQueryTotalSplit node;
		if (Cur().m_kind == ibQueryTokenKind::Ident)
			node.m_name = Next().m_text;
		ExpectKw(ibQueryKeyword::By, ibT("BY after SPLIT"));
		sel.m_totalsSplits.push_back(std::move(node));
		nodeAt = static_cast<int>(sel.m_totalsSplits.size()) - 1;
	};

	// A QUERY MAY OPEN ONE AT ONCE — `BY SPLIT Item SPLIT Unit`, with nothing on the hidden node.
	// Then every node hangs off the grand total, which is the honest reading of "nothing in common".
	if (AcceptKw(ibQueryKeyword::Split))
		openNode();

	do {
		ibQueryTotalDim d;

		// ONE LEVEL, SEVERAL FIELDS — `BY (Partner, Contract)`. The bracket is what says "together":
		// outside it a comma has always separated LEVELS, and that reading is untouched. A single
		// field needs no bracket, so every query written before this parses exactly as it did.
		const bool bracketed = AcceptPunct(ibT('('));
		do {
			d.m_fields.push_back(ParseTotalField());
		} while (bracketed && AcceptPunct(ibT(',')));
		if (bracketed)
			ExpectPunct(ibT(')'), ibT("')' after the fields of one TOTALS level"));

		// [AS] alias — the name this LEVEL answers to. Written after the fields, because the unfold
		// belongs to a dimension and the alias belongs to the level they produce together.
		if (AcceptKw(ibQueryKeyword::As)) {
			if (Cur().m_kind != ibQueryTokenKind::Ident)
				ThrowQueryException(Cur(), _("expected an alias name after AS"));
			d.m_alias = Next().m_text;
		}
		else if (Cur().m_kind == ibQueryTokenKind::Ident) {
			d.m_alias = Next().m_text;
		}
		// ONTO THE NODE IN HAND — the visible one if a SPLIT opened it, the hidden one otherwise.
		if (nodeAt != ibNOT_FOUND) sel.m_totalsSplits[nodeAt].m_levels.push_back(std::move(d));
		else                       sel.m_totalsBy.push_back(std::move(d));

		// A COMMA CONTINUES THIS NODE'S LADDER; `SPLIT` OPENS THE NEXT NODE. Two ways to go on, and
		// they mean different things — which is exactly why the word exists (a bracket could not say
		// it: the brackets are taken by a level of several fields).
		more = AcceptPunct(ibT(','));
		if (!more && AcceptKw(ibQueryKeyword::Split)) {
			openNode();
			more = true;
		}
	} while (more);
}

std::vector<ibString> ibQueryParser::ParseDottedName(bool firstMayBeKeyword)
{
	std::vector<ibString> parts;
	if (Cur().m_kind != ibQueryTokenKind::Ident
	    && !(firstMayBeKeyword && Cur().m_kind == ibQueryTokenKind::Keyword))
		ThrowQueryException(Cur(), _("expected a name"));
	parts.push_back(Next().m_text);
	while (AcceptPunct(ibT('.'))) {
		// ⚠ AFTER A DOT, A KEYWORD IS A NAME. The position decides: nothing but a name can follow a
		// `.`, so there is no ambiguity to resolve and no reason to refuse one.
		//
		// It is not a corner. `Document.Order` is an entirely ordinary metaobject — and `Order`,
		// `Group`, `Index`, `Value`, `Update`, `Elements`, `Count` are all words this language
		// reserves. An application names its documents and its attributes; it does not consult our
		// keyword table first, and it should not have to. Before this, `CAST(Recorder AS
		// Document.Order)` died as "expected a name after '.'", pointing at a word plainly there.
		//
		// `T.Section.(Field, …)` — a tabular section as a nested table, its rows in one column of the row: the language has
		// no column that holds a table, so it is said in words, with the way the rows are read instead (#292).
		if (Cur().IsPunct(ibT('(')))
			ThrowQueryException(Cur(), ibString::Format(
				_("'%s.(...)' - a nested selection of a tabular section is not supported: read the section as a source of its own and join it by Ref"),
				parts.back()));
		if (Cur().m_kind != ibQueryTokenKind::Ident && Cur().m_kind != ibQueryTokenKind::Keyword)
			ThrowQueryException(Cur(), _("expected a name after '.'"));
		parts.push_back(Next().m_text);
	}
	return parts;
}

//////////////////////////////////////////////////////////////////////
// predicate — OR < AND < NOT < comparison < primary
//////////////////////////////////////////////////////////////////////

ibQueryAstExprPtr ibQueryParser::ParsePredicate()
{
	ibQueryAstExprPtr lhs = ParseAnd();
	while (AcceptKw(ibQueryKeyword::Or)) {
		ibQueryAstExprPtr rhs = ParseAnd();
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		n->m_isOr = true; n->m_lhs = lhs; n->m_rhs = rhs;
		lhs = n;
	}
	return lhs;
}

ibQueryAstExprPtr ibQueryParser::ParseAnd()
{
	ibQueryAstExprPtr lhs = ParseNot();
	while (AcceptKw(ibQueryKeyword::And)) {
		ibQueryAstExprPtr rhs = ParseNot();
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		n->m_isOr = false; n->m_lhs = lhs; n->m_rhs = rhs;
		lhs = n;
	}
	return lhs;
}

ibQueryAstExprPtr ibQueryParser::ParseNot()
{
	if (AcceptKw(ibQueryKeyword::Not)) {
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
		n->m_lhs = ParseNot();
		return n;
	}
	return ParseComparison();
}

ibQueryAstExprPtr ibQueryParser::ParseComparison()
{
	const ibQueryToken start = Cur();
	ibQueryAstExprPtr lhs = ParseAddSub();

	// ⭐ A ROW STANDS ONLY BEFORE [NOT] IN (SELECT …), its fields compared with the select's in their order (2026-11-14).
	// Anywhere else it would have to be one value, and it is several: `(a, b) = …`, a list or IN HIERARCHY after it
	// are refused here, where the row meets what follows it.
	if (lhs && lhs->m_kind == ibQueryAstExprKind::Row) {
		const auto ahead = [this](size_t offset) -> const ibQueryToken& {
			return m_toks[m_pos + offset < m_toks.size() ? m_pos + offset : m_toks.size() - 1];
		};
		const size_t in = Cur().IsKeyword(ibQueryKeyword::Not) ? 1 : 0;
		if (!ahead(in).IsKeyword(ibQueryKeyword::In) || !ahead(in + 1).IsPunct(ibT('('))
		    || !ahead(in + 2).IsKeyword(ibQueryKeyword::Select))
			ThrowQueryException(start, _("a row (a, b) stands only before [NOT] IN (SELECT ...), compared with the select's fields in their order"));
	}

	// binary comparison operator
	if (Cur().m_kind == ibQueryTokenKind::Op) {
		const ibString& o = Cur().m_text;
		ibQueryCompareOp op;
		if      (o == ibT("="))  op = ibQueryCompareOp::Eq;
		else if (o == ibT("<>")) op = ibQueryCompareOp::Ne;
		else if (o == ibT("<"))  op = ibQueryCompareOp::Lt;
		else if (o == ibT("<=")) op = ibQueryCompareOp::Le;
		else if (o == ibT(">"))  op = ibQueryCompareOp::Gt;
		else if (o == ibT(">=")) op = ibQueryCompareOp::Ge;
		else return lhs;   // a leftover arithmetic op cannot appear here (ParseAddSub consumed them)
		++m_pos;
		ibQueryAstExprPtr rhs = ParseAddSub();
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Compare);
		n->m_cmp = op; n->m_lhs = lhs; n->m_rhs = rhs;
		return n;
	}

	// [NOT] LIKE / IN / BETWEEN
	const bool negated = AcceptKw(ibQueryKeyword::Not);

	if (AcceptKw(ibQueryKeyword::Like)) {
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Like);
		n->m_negated = negated; n->m_lhs = lhs; n->m_rhs = ParseAddSub();
		return n;
	}
	// ⭐ `<expr> [NOT] REFS <Kind>.<Name>` — the type TEST. Written where LIKE and IN are written,
	// because it is the same sort of thing: a predicate over one operand and a fixed right-hand
	// side. The right side is a TYPE NAME rather than a value, so it is read as a dotted name — the
	// same way CAST reads the type it narrows to. One word is a FAMILY of them (`CatalogRef`,
	// `AnyRef`); whether it is one is the lowering's question, which knows the types.
	if (AcceptKw(ibQueryKeyword::Refs)) {
		const ibQueryToken at = Cur();
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Refs);
		n->m_negated = negated; n->m_lhs = lhs;
		n->m_line = at.m_line; n->m_col = at.m_col;
		n->m_path = ParseDottedName(/*firstMayBeKeyword*/true);
		if (n->m_path.empty())
			ThrowQueryException(at, _("REFS takes a type: <Kind>.<Name>, as CAST does, or a family of them (CatalogRef, AnyRef)"));
		return n;
	}
	if (AcceptKw(ibQueryKeyword::In)) {
		// ⭐⭐ «IN HIERARCHY» IS THE SAME OPERATOR, TOLD HOW FAR DOWN TO LOOK — and it is said in the
		// three words this language already has (TOTALS BY unfolds a dimension by the very same ones).
		// A second VENUE for one vocabulary, not a second vocabulary: a report and a filter that both
		// say "in hierarchy" have to mean the same thing by it.
		ibQueryDimUnfold unfold = ibQueryDimUnfold::Elements;
		if (AcceptKw(ibQueryKeyword::HierarchyOnly))    unfold = ibQueryDimUnfold::HierarchyOnly;
		else if (AcceptKw(ibQueryKeyword::Hierarchy))   unfold = ibQueryDimUnfold::Hierarchy;

		ExpectPunct(ibT('('), ibT("'(' after IN"));
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::In);
		n->m_negated = negated; n->m_lhs = lhs; n->m_unfold = unfold;
		if (unfold != ibQueryDimUnfold::Elements) {
			// ⚠ THE OPERANDS ARE WHAT IS KNOWN BEFORE THE READ — &parameters, a list in one of them, and VALUE(...), a
			// predefined item (#982) — the one way this differs from a plain IN. Expanding a subtree means WALKING DOWN
			// from the values, so they have to be in hand before the read starts; a subquery is not in hand until it
			// runs. (Admitting one would mean either a recursive predicate the filter vocabulary cannot state or a
			// recursive CTE the dialect layer does not spell — a different arc.)
			do {
				const ibQueryToken at = Cur();
				const ibQueryAstExprPtr operand = ParseAddSub();
				if (!operand || (operand->m_kind != ibQueryAstExprKind::Param && operand->m_kind != ibQueryAstExprKind::Value))
					ThrowQueryException(at, _("IN HIERARCHY takes &parameters and VALUE(...): the values have to be in hand to walk down to what is subordinate to them"));
				n->m_list.push_back(operand);
			} while (AcceptPunct(ibT(',')));
		}
		else if (Cur().IsKeyword(ibQueryKeyword::Select))     // lhs IN (SELECT …) — subquery form
			n->m_subquery = ParseSelectStatement();
		else
			do { n->m_list.push_back(ParseAddSub()); } while (AcceptPunct(ibT(',')));
		ExpectPunct(ibT(')'), ibT("')'"));
		return n;
	}
	if (AcceptKw(ibQueryKeyword::Between)) {
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Between);
		n->m_negated = negated; n->m_lhs = lhs;
		n->m_low = ParseAddSub();
		ExpectKw(ibQueryKeyword::And, ibT("AND in BETWEEN"));
		n->m_high = ParseAddSub();
		return n;
	}

	// IS [NOT] NULL  (negation comes AFTER IS, so it cannot have been consumed above)
	if (!negated && AcceptKw(ibQueryKeyword::Is)) {
		const bool isNeg = AcceptKw(ibQueryKeyword::Not);
		ExpectKw(ibQueryKeyword::Null, ibT("NULL after IS"));
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::IsNull);
		n->m_negated = isNeg; n->m_lhs = lhs;
		return n;
	}

	if (negated)
		ThrowQueryException(Cur(), _("expected LIKE / IN / BETWEEN after NOT"));

	// bare primary (a boolean column / a parenthesized predicate)
	return lhs;
}

// Arithmetic — standard precedence (+ - below * / %). The column-based L3 door does not execute a
// computed expression yet, so the lowering rejects an Arith node; the parser stays complete.
ibQueryAstExprPtr ibQueryParser::ParseAddSub()
{
	return ParseAddSubFrom(ParseMulDiv());
}

// ⭐⭐ THE SAME LEVEL, ENTERED WITH ITS LEFT OPERAND ALREADY READ. One caller has to: ORDER BY reads
// its item as a NAME first (a keyword there is an attribute name — `ORDER BY Order` must keep
// working), and only then discovers an operator behind it. Without this it stopped at the operator
// and the query died as "unexpected text after the query" — `ORDER BY Price * Qty` did not parse at
// all (measured in CI, 2026-09-04).
//
// Split rather than repeated: precedence is stated ONCE, here, and both entrances walk the same
// loop. A second copy of "* binds tighter than +" is a second copy that eventually disagrees.
ibQueryAstExprPtr ibQueryParser::ParseAddSubFrom(ibQueryAstExprPtr lhs)
{
	for (;;) {
		ibQueryArithOp op;
		if      (Cur().IsOp(ibT("+"))) op = ibQueryArithOp::Add;
		else if (Cur().IsOp(ibT("-"))) op = ibQueryArithOp::Sub;
		else break;
		const ibQueryToken at = Cur(); ++m_pos;
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Arith);
		n->m_arith = op; n->m_lhs = lhs; n->m_rhs = ParseMulDiv();
		n->m_line = at.m_line; n->m_col = at.m_col;
		lhs = n;
	}
	return lhs;
}

ibQueryAstExprPtr ibQueryParser::ParseMulDiv()
{
	return ParseMulDivFrom(ParsePrimary());
}

ibQueryAstExprPtr ibQueryParser::ParseMulDivFrom(ibQueryAstExprPtr lhs)
{
	for (;;) {
		ibQueryArithOp op;
		if      (Cur().IsOp(ibT("*"))) op = ibQueryArithOp::Mul;
		else if (Cur().IsOp(ibT("/"))) op = ibQueryArithOp::Div;
		else if (Cur().IsOp(ibT("%"))) op = ibQueryArithOp::Mod;
		else break;
		const ibQueryToken at = Cur(); ++m_pos;
		auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Arith);
		n->m_arith = op; n->m_lhs = lhs; n->m_rhs = ParsePrimary();
		n->m_line = at.m_line; n->m_col = at.m_col;
		lhs = n;
	}
	return lhs;
}

// CASE WHEN <predicate> THEN <expr> [WHEN … THEN …] [ELSE <expr>] END (searched form).
//
// ⭐ A BRANCH'S VALUE MAY BE A CONDITION — `ELSE T.Company = &Company`, its value a Boolean, as a condition standing where
// a value is asked always is (IsConditionAst). Read as one operand, the comparison stopped at its `=` with "expected
// END", and `CASE WHEN &C = value(…EmptyRef) THEN TRUE ELSE T.Company = &Company END` is how an optional filter is
// written (#740).
ibQueryAstExprPtr ibQueryParser::ParseCase()
{
	const ibQueryToken kw = Cur();
	ExpectKw(ibQueryKeyword::Case, ibT("CASE"));
	auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Case);
	n->m_line = kw.m_line; n->m_col = kw.m_col;

	do {
		ExpectKw(ibQueryKeyword::When, ibT("WHEN"));
		ibQueryAstExprPtr cond = ParsePredicate();
		ExpectKw(ibQueryKeyword::Then, ibT("THEN"));
		ibQueryAstExprPtr val = ParsePredicate();
		n->m_cases.emplace_back(cond, val);
	} while (Cur().IsKeyword(ibQueryKeyword::When));

	if (AcceptKw(ibQueryKeyword::Else))
		n->m_else = ParsePredicate();
	ExpectKw(ibQueryKeyword::End, ibT("END"));
	return n;
}

// ⭐ `ISNULL(a, b)` — "a, and b where a is nothing". Read as the CASE it is:
//
//     CASE WHEN a IS NULL THEN b ELSE a END
//
// Nothing below the parser learns a new node: the lowering, every provider and every dialect already
// carry CASE, so the substitution works the day it is written — including inside an aggregate, a
// condition or a nested table.
//
// ⚠ AND THE SPELLING DOES NOT SURVIVE THE ROUND TRIP: written `ISNULL`, it comes back as the CASE.
// That is the price of not adding a node, and it is a real one — a reader who wrote the short form
// finds the long one. Keeping the word would mean its own AST kind, its own rendering and its own
// lowering; worth doing when the short form earns its keep, not before.
// A SCALAR CALL — the second family of calls, read where a name stands before a `(`.
//
// ⭐ THE ARGUMENT COUNT IS THE TABLE'S ANSWER, not a number written here. Each call declares its own
// range beside its word (core/query/queryKeywords.cpp), so `DATEADD` needing three is stated in ONE place — the
// same place the palette writes its skeleton from and the syntax helper reads its signature out of.
// A count checked here against a literal would be a second authority on the language, free to
// disagree with the first the day a call gains an optional argument (DATETIME already has four).
ibQueryAstExprPtr ibQueryParser::ParseScalarCall(ibQueryScalarFn fn)
{
	const ibQueryToken name = Cur();
	++m_pos;                                        // the name
	ExpectPunct(ibT('('), ibT("'(' after a function name"));

	auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::ScalarCall);
	e->m_scalar = fn;
	e->m_line = name.m_line; e->m_col = name.m_col;

	if (!Cur().IsPunct(ibT(')')))
		do { e->m_args.push_back(ParsePredicate()); } while (AcceptPunct(ibT(',')));

	ExpectPunct(ibT(')'), ibT("')'"));

	size_t least = 0, most = 0;
	if (ibQueryScalarFnArity(fn, least, most) && (e->m_args.size() < least || e->m_args.size() > most)) {
		const ibString word = ibQueryScalarFnText(fn);
		if (least == most)
			ThrowQueryException(name, ibString::Format(
				_("%s takes %u argument(s), %u given"), word,
				static_cast<unsigned>(least), static_cast<unsigned>(e->m_args.size())));
		else
			ThrowQueryException(name, ibString::Format(
				_("%s takes between %u and %u arguments, %u given"), word,
				static_cast<unsigned>(least), static_cast<unsigned>(most),
				static_cast<unsigned>(e->m_args.size())));
	}
	return e;
}

ibQueryAstExprPtr ibQueryParser::ParseIsNullCall()
{
	const ibQueryToken kw = Cur();
	ExpectKw(ibQueryKeyword::IsNull, ibT("ISNULL"));
	ExpectPunct(ibT('('), ibT("'(' after ISNULL"));
	ibQueryAstExprPtr value = ParsePredicate();
	ExpectPunct(ibT(','), ibT("',' - ISNULL takes the value and what to use when it is null"));
	ibQueryAstExprPtr fallback = ParsePredicate();
	ExpectPunct(ibT(')'), ibT("')' after ISNULL"));

	auto isNull = ibQueryAstExpr::Make(ibQueryAstExprKind::IsNull);
	isNull->m_lhs = value;
	isNull->m_line = kw.m_line; isNull->m_col = kw.m_col;

	auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Case);
	n->m_line = kw.m_line; n->m_col = kw.m_col;
	n->m_cases.emplace_back(isNull, fallback);
	n->m_else = value;
	return n;
}

ibQueryAstExprPtr ibQueryParser::ParsePrimary()
{
	const ibQueryToken& tk = Cur();
	// The frame is already this call. Another parenthesized primary would be
	// another frame, and a query of nothing but brackets used to run off the
	// stack with no refusal.
	if (ibFiber::StackLow())
		ThrowQueryException(tk, _("it is nested deeper than the stack allows"));

	// The word another dialect asks "who has none" by. Read as a field's name, it was refused at the bracket after it, about
	// a text after the query (2026-12-30).
	if (tk.m_kind == ibQueryTokenKind::Ident && tk.m_text.IsSameAs(ibT("EXISTS"), false)
	    && Peek().m_kind == ibQueryTokenKind::Punct && Peek().m_text == ibT("("))
		ThrowQueryException(tk, _("there is no EXISTS: whether something is among others is asked by <field> IN (SELECT ...), "
			"and what has none - by LEFT JOIN (SELECT ...) AS T ON ... WHERE T.<field> IS NULL"));

	// ⭐ A LEADING MINUS — `-Quantity`, `SELECT -Amount AS Refund`, `ORDER BY -Total`. It is how a
	// person writes "the other direction", and the grammar simply had no place for it: the parser
	// looked for a column, a literal or a parameter and answered "expected a column, literal, or
	// parameter" pointing at the minus (measured 2026-09-04). The workaround people find is
	// `0 - Quantity`, which works — and is exactly what this builds, so nothing downstream learns a
	// new node: the AST, the renderer, the lowering and all four drivers keep the one arithmetic
	// they already have. A leading PLUS is accepted and dropped, being a no-op said out loud.
	if (tk.m_kind == ibQueryTokenKind::Op && (tk.m_text == ibT("-") || tk.m_text == ibT("+"))) {
		const bool negate = tk.m_text == ibT("-");
		const unsigned int line = tk.m_line, col = tk.m_col;
		++m_pos;
		ibQueryAstExprPtr operand = ParsePrimary();
		if (!negate)
			return operand;
		auto zero = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		zero->m_literal = ibVariant(ibNumber(0));
		zero->m_line = line; zero->m_col = col;
		auto neg = ibQueryAstExpr::Make(ibQueryAstExprKind::Arith);
		neg->m_arith = ibQueryArithOp::Sub;
		neg->m_lhs = zero; neg->m_rhs = operand;
		neg->m_line = line; neg->m_col = col;
		return neg;
	}

	if (tk.IsKeyword(ibQueryKeyword::IsNull))
		return ParseIsNullCall();

	// parenthesized sub-predicate / arithmetic — or a ROW, `(a, b)`, when a comma follows the first
	if (tk.IsPunct(ibT('('))) {
		++m_pos;
		ibQueryAstExprPtr e = ParsePredicate();
		if (Cur().IsPunct(ibT(','))) {
			// ⭐ A ROW is compared with a select's fields in their order, and with nothing else — ParseComparison
			// says so where the row meets what follows it.
			auto row = ibQueryAstExpr::Make(ibQueryAstExprKind::Row);
			row->m_line = tk.m_line; row->m_col = tk.m_col;
			row->m_args.push_back(e);
			while (AcceptPunct(ibT(',')))
				row->m_args.push_back(ParsePredicate());
			e = row;
		}
		ExpectPunct(ibT(')'), ibT("')'"));
		if (m_overNamesArea)
			ParseArea(e);
		return e;
	}

	// CASE expression
	if (tk.IsKeyword(ibQueryKeyword::Case))
		return ParseCase();

	// aggregate function
	//
	// ⭐⭐ AN AGGREGATE NAME WITHOUT A `(` IS A COLUMN, and this is the FOURTH place that rule has
	// been needed — ORDER BY items, names after a `.`, the keyword branch below, and now here. A
	// application is entitled to call an attribute `Sum`, `Count` or `Min`; our grammar is not a
	// fact about the user's data, and a document line that stores its total in a field called `Sum`
	// is the most ordinary thing in an accounting base there is.
	//
	// MEASURED 2026-09-07: `SELECT SUM(Sum) FROM Document.GoodsIssue.Goods` died with "expected '('
	// after an aggregate function" pointing at the INNER word — a message that describes the
	// parser's state rather than the caller's mistake, and that reads as if the query language were
	// broken. `SUM(g.Sum)` worked, which made it look like a rule about qualification. It was not;
	// it was this branch taking the word before asking whether a call follows.
	if (IsAggregateKw(tk) && PeekIsPunct(1, ibT('(')))
		return ParseAggregate();

	// a row's place — RANK(…) / RECORDAUTONUMBER(…)
	if (tk.m_kind == ibQueryTokenKind::Keyword && ibIsRankingKeyword(tk.m_keyword))
		return ParseRanking();

	// value(<Kind>.<Name>.<Member>) — a literal reference constant (empty ref / predefined), resolved at lowering.
	// Without a `(` it is a COLUMN, as an aggregate's name is: a constant's one field is called `Value`, and
	// `SELECT Value FROM Constant.Rate` died on "expected '(' after VALUE" (2026-11-11).
	if (tk.IsKeyword(ibQueryKeyword::Value) && PeekIsPunct(1, ibT('(')))
		return ParseValueConstant();

	// CAST(<expr> AS <Kind>.<Name>) [ . field … ] — narrow a composite reference so it can be walked.
	if (tk.IsKeyword(ibQueryKeyword::Cast))
		return ParseCast();

	// keyword literals: TRUE / FALSE / NULL
	if (tk.IsKeyword(ibQueryKeyword::True)) {
		++m_pos;
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = ibVariant(true);
		return e;
	}
	if (tk.IsKeyword(ibQueryKeyword::False)) {
		++m_pos;
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = ibVariant(false);
		return e;
	}
	if (tk.IsKeyword(ibQueryKeyword::Null)) {
		++m_pos;
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = ibVariant(ibValueTypes::TYPE_NULL);
		return e;
	}
	// ⭐ …AND `UNDEFINED` — THE RUNTIME'S OWN EMPTY VALUE, the same one a script writes by that name
	// (Max, 2026-09-24: "Undefined is just the runtime's empty value"). The word is not being invented for
	// the query: it is being let in, so a query can say what every other tier already says.
	//
	// ⚠ NOT `NULL`, which is the DATABASE's absence — a join that did not match, a column with nothing in
	// it. The two meet in the same cell often enough to be taken for one, and they part the moment the
	// field could hold an EMPTY REFERENCE: that is a value OF A TYPE, and this is a value of none
	// (queryKeywords.h).
	if (tk.IsKeyword(ibQueryKeyword::Undefined)) {
		++m_pos;
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = ibVariant(ibValueTypes::TYPE_EMPTY);
		return e;
	}

	// ⭐⭐ A SCALAR CALL IS RECOGNISED BY POSITION, NOT BY OWNING THE WORD.
	//
	// `YEAR`, `MONTH`, `DAY`, `TYPE` are words an application is entitled to use for its own
	// attributes, and a virtual table already spells its periodicity with them. So they are NOT in
	// the keyword table (queryKeywords.h says why at length): a name followed by `(` is a call —
	// nothing else can stand there, since a column is never invoked — and the very same name
	// standing alone is still the field it always was.
	if (tk.m_kind == ibQueryTokenKind::Ident && PeekIsPunct(1, ibT('('))) {
		const ibQueryScalarFn fn = ibFindQueryScalarFn(tk.m_text.Upper());
		if (fn != ibQueryScalarFn::None)
			return ParseScalarCall(fn);
		ThrowQueryException(tk, WithAdvice(ibString::Format(_("'%s' is not a function of the query language"), tk.m_text), tk.m_text));
	}

	// column path
	if (tk.m_kind == ibQueryTokenKind::Ident) {
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		e->m_line = tk.m_line; e->m_col = tk.m_col;
		e->m_path = ParseDottedName();
		return e;
	}

	// number / string / date constant
	if (tk.m_kind == ibQueryTokenKind::Number ||
	    tk.m_kind == ibQueryTokenKind::String ||
	    tk.m_kind == ibQueryTokenKind::Date) {
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		e->m_literal = tk.m_literal;
		e->m_line = tk.m_line; e->m_col = tk.m_col;
		++m_pos;
		return e;
	}

	// &parameter
	if (tk.m_kind == ibQueryTokenKind::Param) {
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
		e->m_paramName = tk.m_text;
		e->m_line = tk.m_line; e->m_col = tk.m_col;
		++m_pos;
		return e;
	}

	// ⭐⭐ AND WHATEVER KEYWORD IS STILL STANDING HERE IS A NAME.
	//
	// Every keyword that can BEGIN an expression has already been taken above — SELECT (subquery),
	// CASE, NOT, the aggregates, VALUE, CAST, TRUE / FALSE / NULL. One that reaches this line is in a
	// position where nothing but a column may stand, so there is nothing left for it to be, and the
	// question needs no list of exceptions to answer: the structure of this function has answered it.
	//
	// It is the same rule already written into ORDER BY items and into names after a `.`, arriving at
	// the third place that needed it. An application is entitled to call an attribute `Order`, `Value`
	// or `Count` — those are ordinary words, and OUR grammar is not a fact about the user's data. An
	// enumeration's own `Order` column made the list that selected it die on "expected a column,
	// literal, or parameter", and the form came back empty with no visible reason.
	if (tk.m_kind == ibQueryTokenKind::Keyword) {
		auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		e->m_line = tk.m_line; e->m_col = tk.m_col;
		e->m_path = ParseDottedName(/*firstMayBeKeyword*/true);
		return e;
	}

	ThrowQueryException(tk, _("expected a column, literal, or parameter"));
	return nullptr;   // unreachable — Fail always throws
}

ibQueryAstExprPtr ibQueryParser::ParseAggregate()
{
	const ibQueryToken& tk = Cur();
	const ibQueryKeyword fn = tk.m_keyword;
	++m_pos;

	ExpectPunct(ibT('('), ibT("'(' after an aggregate function"));

	auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Func);
	e->m_func = fn; e->m_line = tk.m_line; e->m_col = tk.m_col;

	// DISTINCT INSIDE THE CALL — `COUNT(DISTINCT Board)`. Read before the argument because that is
	// where SQL puts it, and it belongs to THIS call: the statement's own DISTINCT is a different
	// question (whole rows, not one column's values).
	if (AcceptKw(ibQueryKeyword::Distinct))
		e->m_distinctArg = true;

	if (Cur().IsOp(ibT("*"))) {
		++m_pos;
		if (fn != ibQueryKeyword::Count)
			ThrowQueryException(tk, _("'*' is only valid as COUNT(*)"));
		if (e->m_distinctArg)
			ThrowQueryException(tk, _("COUNT(DISTINCT *) has no meaning: name the field whose different values to count"));
		e->m_star = true;
	}
	else {
		e->m_arg = ParseAddSub();   // a column path, or an arithmetic expression (SUM(Qty * Price))
	}

	ExpectPunct(ibT(')'), ibT("')'"));
	if (m_overNamesArea)
		ParseArea(e);
	else
		ParseWindowSuffix(*e);   // …OVER … — the call folds the rows that share its fields instead of a group
	return e;
}

// ⭐⭐ `OVER <level>` — over WHAT a figure of TOTALS is computed, bound as a window's OVER is in the selection: to the call it stands after,
// so a share is `SUM(Amount) * 100 / SUM(Amount) OVER Product` in both. Of several calls at once it is written after the brackets round
// them: `(SUM(Accrued) - SUM(Deducted)) OVER Employee`. A level of a branch is addressed through it: `OVER ByCharacteristic.Series`;
// the whole of the report is OVERALL.
//
// It was the area of the whole figure wherever it stood, and a share written as in the selection was 100 on every line (2027-01-01).
//
// ⚠ NOT the `OVER (…)` of a window: that one partitions ROWS. Here we are past the ladder, among NODES, so what follows names levels,
// never fields. ⭐ ONE NAME, OR SEVERAL IN BRACKETS: the window in the constructor ticks groupings, and a person may tick more than one.
void ibQueryParser::ParseArea(const ibQueryAstExprPtr& over)
{
	const ibQueryToken at = Cur();
	if (!AcceptKw(ibQueryKeyword::Over))
		return;
	const bool bracketed = AcceptPunct(ibT('('));
	// ⭐ A GROUPING MAY BE NAMED AFTER A KEYWORD — the same rule, and the same reason, as a totals FIELD (see ParseTotalField): a
	// constant's attribute is literally `Value`, and `VALUE` is a word of this language. `OVER (Posted, Value)` died as "expected a
	// name" without it (Max, live, 2026-08-27). The words that structure the clause here are `AS` and `BY`.
	const auto nameHere = [this]() -> ibString {
		if (Cur().m_kind == ibQueryTokenKind::Ident)
			return Next().m_text;
		if (Cur().m_kind == ibQueryTokenKind::Keyword
		    && Cur().m_keyword != ibQueryKeyword::As && Cur().m_keyword != ibQueryKeyword::By)
			return Next().m_text;
		return ibString();
	};
	ibString area;
	do {
		ibString one = nameHere();
		if (one.IsEmpty())
			ThrowQueryException(Cur(), _("expected a grouping name after OVER: the level this figure is computed over"));
		if (AcceptPunct(ibT('.'))) {      // <branch>.<level> — the branch qualifies the level
			const ibString level = nameHere();
			if (level.IsEmpty())
				ThrowQueryException(Cur(), _("expected a grouping name after the branch name in OVER"));
			one += ibT(".") + level;
		}
		if (!area.IsEmpty())
			area += ibT(", ");
		area += one;
	} while (bracketed && AcceptPunct(ibT(',')));
	if (bracketed)
		ExpectPunct(ibT(')'), ibT("')' closing the OVER list"));

	// …to the call itself, or to each of those in the brackets that has none of its own.
	bool taken = false;
	ibQueryForEachCall(over, [&](const ibQueryAstExprPtr& call) {
		if (call->m_scope.IsEmpty())
			call->m_scope = area;
		taken = true;
	});
	if (!taken)
		ThrowQueryException(at, _("OVER in TOTALS is written after a call, or after the brackets round several: (SUM(a) - SUM(b)) OVER Level"));
}

std::vector<ibQueryOrderItem> ibQueryParser::ParseSortKeys()
{
	std::vector<ibQueryOrderItem> keys;
	do {
		ibQueryOrderItem key;
		key.m_expr = ParseAddSub();
		if (AcceptKw(ibQueryKeyword::Desc))     key.m_ascending = false;
		else if (AcceptKw(ibQueryKeyword::Asc)) key.m_ascending = true;
		keys.push_back(key);
	} while (AcceptPunct(ibT(',')));
	return keys;
}

// ⭐⭐ RANK(Turnover DESC) [OVER Item] and RECORDAUTONUMBER([Date, Number]) [OVER Item] — a row's place. What it is measured by
// is the ARGUMENT, so the call is filled in as any other: the field in one cell, over what in the next (Max, 2026-08-27: "can we
// do without OVER and ORDER BY altogether?"). A number asked by nothing goes by the order of the rows it is asked of.
ibQueryAstExprPtr ibQueryParser::ParseRanking()
{
	const ibQueryToken& tk = Cur();
	const ibQueryKeyword fn = tk.m_keyword;
	++m_pos;

	ExpectPunct(ibT('('), ibT("'(' after a ranking function"));

	auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Func);
	e->m_func = fn; e->m_line = tk.m_line; e->m_col = tk.m_col;

	std::vector<ibQueryOrderItem> keys;
	if (!Cur().IsPunct(ibT(')')))
		keys = ParseSortKeys();
	else if (fn == ibQueryKeyword::Rank)
		ThrowQueryException(tk, _("RANK needs the field its place is measured by: RANK(Field DESC)"));
	ExpectPunct(ibT(')'), ibT("')'"));

	if (m_overNamesArea)
		ParseArea(e);
	else
		ParseWindowSuffix(*e);
	if (!e->m_over)
		e->m_over = std::make_shared<ibQueryAstWindow>();
	if (!e->m_over->m_orderBy.empty())
		ThrowQueryException(tk, _("what a place is measured by is written in its own brackets: RANK(Field DESC) OVER Item"));
	e->m_over->m_orderBy = std::move(keys);
	return e;
}

// …OVER <field> | OVER ( [field, …] [ORDER BY field [ASC|DESC], …] ) | OVER OVERALL, shared by both kinds of call. Absent =
// an ordinary aggregate, and that is the common case — so this reads one token and leaves.
//
// The same shapes TOTALS reads its area in, and read there on its own account (ParseArea): an area names levels, this names
// fields of the rows.
void ibQueryParser::ParseWindowSuffix(ibQueryAstExpr& call)
{
	if (!AcceptKw(ibQueryKeyword::Over))
		return;

	auto window = std::make_shared<ibQueryAstWindow>();
	if (AcceptPunct(ibT('('))) {
		if (Cur().m_kind == ibQueryTokenKind::Ident && Cur().m_text.IsSameAs(ibT("PARTITION"), false) && Peek().IsKeyword(ibQueryKeyword::By))
			ThrowQueryException(Cur(), _("the fields are named straight after OVER: SUM(Amount) OVER Item, or SUM(Amount) OVER (Item ORDER BY Date)"));
		if (!Cur().IsKeyword(ibQueryKeyword::Order) && !Cur().IsPunct(ibT(')')))
			do { window->m_partitionBy.push_back(ParseAddSub()); } while (AcceptPunct(ibT(',')));
		if (AcceptKw(ibQueryKeyword::Order)) {
			ExpectKw(ibQueryKeyword::By, ibT("BY after ORDER"));
			window->m_orderBy = ParseSortKeys();
		}
		ExpectPunct(ibT(')'), ibT("')' closing OVER"));
	}
	else if (!AcceptKw(ibQueryKeyword::Overall)) {
		const ibQueryToken& at = Cur();
		if (at.m_kind != ibQueryTokenKind::Ident && at.m_kind != ibQueryTokenKind::Keyword)
			ThrowQueryException(at, _("expected a field after OVER, several of them in brackets, or OVERALL"));
		auto field = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		field->m_line = at.m_line; field->m_col = at.m_col;
		field->m_path = ParseDottedName(/*firstMayBeKeyword*/true);
		window->m_partitionBy.push_back(field);
	}
	call.m_over = window;
}

// VALUE( <Kind>.<Name>.<Member> ) — a LITERAL reference constant: the empty reference of a metaobject
// (`value(Catalog.Currencies.EmptyRef)`) or one of its predefined items (`value(Catalog.Currencies.Dollar)`).
// The name is NOT resolved here (the AST is metadata-free) — the dotted path is carried as-is and resolved at
// lowering, where the application is in scope. The resolved value then flows as a bound
// value, exactly like a &parameter.
ibQueryAstExprPtr ibQueryParser::ParseValueConstant()
{
	const ibQueryToken& tk = Cur();
	++m_pos;

	ExpectPunct(ibT('('), ibT("'(' after VALUE"));

	auto e = ibQueryAstExpr::Make(ibQueryAstExprKind::Value);
	e->m_line = tk.m_line; e->m_col = tk.m_col;
	e->m_path = ParseDottedName();

	ExpectPunct(ibT(')'), ibT("')'"));
	return e;
}

// CAST( <expr> AS <Kind>.<Name> ) [ . field … ]
//
// ⚠ THE TRAILING PATH IS THE WHOLE POINT, and it decides the shape. `CAST(x AS T)` on its own is a
// Cast node; `CAST(x AS T).A.B` is a COLUMN whose path is {A, B} and whose root (m_arg) is the cast.
//
// That is not a trick — it is what the construction MEANS. A cast says which of a composite
// reference's types is meant; what you do with it is walk into that type. Making the walk an
// ordinary Column means every mechanism that already resolves a dot-walk resolves this one too,
// with the cast supplying only the queryable the walk starts on.
ibQueryAstExprPtr ibQueryParser::ParseCast()
{
	const ibQueryToken& tk = Cur();
	++m_pos;

	ExpectPunct(ibT('('), ibT("'(' after CAST"));

	auto cast = ibQueryAstExpr::Make(ibQueryAstExprKind::Cast);
	cast->m_line = tk.m_line; cast->m_col = tk.m_col;
	cast->m_arg = ParsePredicate();

	ExpectKw(ibQueryKeyword::As, ibT("AS in CAST"));
	// THE TARGET TYPE, as the language names a source: `Document.Order`. Written the same way a FROM
	// writes it, because it IS the same thing — the table whose fields the walk continues into.
	const ibQueryToken& typeAt = Cur();
	cast->m_path = ParseDottedName();
	// …OR A PRIMITIVE, WITH ITS QUALIFIERS: `Number(15, 2)`, `String(50)`, `Date(Date)`. Kept as literals in
	// m_args in written order — a number as the number, a word as its text — and read by ibQueryCastType.
	if (AcceptPunct(ibT('('))) {
		do {
			const ibQueryToken& q = Cur();
			if (q.m_kind != ibQueryTokenKind::Number && q.m_kind != ibQueryTokenKind::Ident
			    && q.m_kind != ibQueryTokenKind::Keyword)
				ThrowQueryException(q, _("expected a number or a word qualifying the cast type"));
			auto qualifier = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
			qualifier->m_line = q.m_line; qualifier->m_col = q.m_col;
			qualifier->m_literal = q.m_kind == ibQueryTokenKind::Number ? q.m_literal : ibVariant(q.m_text);
			cast->m_args.push_back(qualifier);
			++m_pos;
		} while (AcceptPunct(ibT(',')));
		ExpectPunct(ibT(')'), ibT("')' after the qualifiers of the cast type"));
	}
	ibString wrong;
	ibTypeDescription primitive;
	if (!ReadCastPrimitive(*cast, primitive, wrong) && !cast->m_args.empty())
		wrong = _("only a primitive type is qualified: Number(15, 2), String(50), Date(Date)");
	if (!wrong.IsEmpty())
		ThrowQueryException(typeAt, wrong);
	ExpectPunct(ibT(')'), ibT("')' after the cast type"));

	// ⚠ THE DOT IS CONSUMED, not merely looked at. Peeking and then calling ParseDottedName left the
	// `.` as the current token, and that reader wants a NAME first — so every `CAST(x AS T).Field`
	// died as "expected a name", pointing at the dot it had just recognised.
	if (!AcceptPunct(ibT('.')))
		return cast;

	auto column = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
	column->m_line = tk.m_line; column->m_col = tk.m_col;
	column->m_arg  = cast;              // the walk starts HERE, not on a source alias
	column->m_path = ParseDottedName(/*firstMayBeKeyword*/true); // …and continues through these
	return column;
}
