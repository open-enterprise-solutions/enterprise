////////////////////////////////////////////////////////////////////////////
//	Description : the query tools — what can be asked, and of what
////////////////////////////////////////////////////////////////////////////
//
// ⭐ THIS IS A DOOR ONTO WORK ALREADY DONE. query/queryConstructorModel.h is the
// constructor's BACKEND half — built so the window above it knows nothing about
// metadata, and therefore built exactly right for a caller that is not a window
// at all. Two rules are written into that file and both are why these tools are
// three lines each instead of a walk of their own:
//
//   the catalogue of sources is a WALK over the factory, never a list — so a
//   metatype registered tomorrow is queryable here the day it registers;
//   the fields are ASKED OF THE SOURCE — a register's balance answers with its
//   own columns, a nested query with its projections.
//
// WHY IT MATTERS FOR SOMETHING WRITING QUERIES. Knowing the grammar is not the
// hard part; knowing what exists is. `Catalog.Goods` versus
// `AccumulationRegister.StockBalance.Balance`, which of them takes parameters,
// which field can be walked through a reference — none of that is guessable,
// all of it is answerable.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"
#include "mcpToolQuery.h"

#include "backend/metadataApplication.h"
#include "backend/query/queryConstructorModel.h"
#include "backend/query/queryableFactory.h"      // ibQuerySourceParameter — what a virtual table takes
#include "backend/query/queryException.h"
#include "backend/query/queryLowering.h"
#include "core/query/queryParser.h"
#include "backend/query/queryable.h"

#include "core/stringTokenizer.h"

namespace {

ibDataValue FieldEntry(const ibQueryConstructorField& field)
{
	std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();

	// The technical name is what a query writes; the presentation is what a
	// person reads. Both, and named apart — putting a synonym into a query is
	// the mistake this distinction exists to prevent.
	node->SetValue(ibT("name"), field.m_name);
	if (!field.m_presentation.IsEmpty() && field.m_presentation != field.m_name)
		node->SetValue(ibT("title"), field.m_presentation);
	if (!field.m_source.IsEmpty())
		node->SetValue(ibT("source"), field.m_source);

	// A reference can be walked one level further — a COMPOSITE one too: the query branches per
	// alternative and coalesces the leaf, so what is offered here is what the walk can then do.
	if (field.m_reference)
		node->AddField(ibT("reference"), ibDataValue::Bool(true));

	return ibDataValue::Child(node);
}

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgContains()
{
	static const ibArg s_a(ibT("contains"), ibArg::Kind::Text,
		ibMcpText("Narrow to paths containing this text. Omit for all of them."));
	return s_a;
}

const ibArg& ArgPath()
{
	static const ibArg s_a(ibT("path"), ibArg::Kind::Text,
		ibMcpText("The source's dotted path, as query_sources gives it - optionally followed by "
			"reference fields to step through, exactly as a query would write them "
			"(`AccumulationRegister.GoodsInWarehouses.Recorder`)."), /*required*/ true);
	return s_a;
}

const ibArg& ArgText()
{
	static const ibArg s_a(ibT("text"), ibArg::Kind::Text,
		ibMcpText("The query text, exactly as it would be written in the module - the whole package "
			  "if it is one."), /*required*/ true);
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// query_sources
//---------------------------------------------------------------------------
class ibMcpToolQuerySources : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("query_sources"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking at what a query can read from");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Everything a query may read from in this application, by the dotted path a "
			"query names it with - Catalog.Goods, AccumulationRegister.StockBalance.Balance and "
			"the rest. Ask this before writing a FROM: the names are this application's, and "
			"a virtual table is not guessable from the register's name.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString contains = ArgContains().Text(params);

		ibQueryConstructorModel model(activeMetaData);

		std::vector<ibDataValue> sources;
		for (const ibQueryConstructorSource& source : model.GetSources()) {

			const ibString path = source.Text();
			if (!contains.IsEmpty() && path.Lower().Find(contains.Lower()) == ibNOT_FOUND)
				continue;

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("path"), path);
			if (!source.m_presentation.IsEmpty() && source.m_presentation != path)
				entry->SetValue(ibT("title"), source.m_presentation);

			sources.push_back(ibDataValue::Child(entry));
		}

		result.AddField(ibT("sources"), ibDataValue::Array(sources));
		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolQuerySources);

//---------------------------------------------------------------------------
// query_fields
//---------------------------------------------------------------------------
class ibMcpToolQueryFields : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("query_fields"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("looking at the fields of %s"),
			ArgPath().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("The fields of one query source, with the name a query writes and the words a "
			"person reads. A field marked as a reference can be walked further with a dot - and "
			"ASKING WHAT IS BEHIND IT IS THIS SAME VERB: name the source and then the reference "
			"fields to step through, as a query would write them. A reference to several types is "
			"walked too, and answers with what all of them offer, the same names merged - which is "
			"what the query does with them, one column whichever type a row turns out to hold.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgPath() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString path = ArgPath().Text(params);
		if (path.IsEmpty()) {
			refusal = ibMcpText("No source named.");
			return false;
		}

		ibQueryConstructorModel model(activeMetaData);

		// The source is named the way a query names it, so it is built the way a
		// query builds it — one AST node, not a lookup of our own. The path is a
		// SEQUENCE of segments, which is why the dots are split rather than kept:
		// "AccumulationRegister.StockBalance.Balance" is three answers to three
		// questions, not one string.
		ibQuerySource source;
		ibStringTokenizer segments(path, ibT("."));
		while (segments.HasMoreTokens())
			source.m_name.push_back(segments.GetNextToken());

		const ibQueryPackage empty;
		std::vector<ibQueryConstructorField> fields = model.GetFields(source, empty, 0);

		// ⭐⭐ AND IF THAT IS NOT A SOURCE, THE TAIL IS A WALK. A path names a source, then possibly
		// fields to step THROUGH — which is the same [+] the studio's field tree makes, and the
		// only way to ask what is behind a reference. Asked here by shortening the source until it
		// resolves, because a source is itself two or three segments (a register and its virtual
		// table), so where the source ends cannot be assumed — it has to be found.
		//
		// Until this, a caller was told a field was a reference and then refused when asking what
		// was behind it.
		if (fields.empty() && source.m_name.size() > 1) {

			for (size_t tail = 1; tail < source.m_name.size() && fields.empty(); ++tail) {

				ibQuerySource head;
				head.m_name.assign(source.m_name.begin(), source.m_name.end() - tail);

				std::vector<ibQueryConstructorField> level = model.GetFields(head, empty, 0);
				if (level.empty())
					continue;

				// Step through the remaining segments, each of which must name a reference field of
				// the level above it.
				for (size_t i = source.m_name.size() - tail; i < source.m_name.size(); ++i) {

					const ibQueryConstructorField* found = nullptr;
					for (const ibQueryConstructorField& field : level)
						if (field.m_name.IsSameAs(source.m_name[i], false)) { found = &field; break; }

					if (found == nullptr || !found->m_reference) {
						level.clear();
						break;   // not a name of this level, or a leaf — nothing is behind it
					}

					// ⭐ ONE TYPE, ONE SET OF FIELDS — and a composite is answered per type rather
					// than merged. Two documents both have a `Date`, and one merged line would hide
					// that they are two; `source` says which type each came out of, the same way
					// the query constructor draws a level per type. What the query DOES with them
					// is the other question — there they are one column, coalesced.
					const std::vector<ibQueryConstructorField> branches =
						model.GetReferenceBranches(found->m_type);

					level.clear();
					for (const ibQueryConstructorField& branch : branches)
						for (ibQueryConstructorField& behind
						     : model.GetReferenceFields(branch.m_referenceClsid, branch.m_name))
							level.push_back(std::move(behind));
				}

				fields = std::move(level);
			}
		}

		if (fields.empty()) {
			refusal = ibString::Format(
				ibMcpText("'%s' answers with no fields - check the path with query_sources."), path);
			return false;
		}

		std::vector<ibDataValue> out;
		for (const ibQueryConstructorField& field : fields)
			out.push_back(FieldEntry(field));

		std::vector<ibDataValue> parameters;
		for (const ibQuerySourceParameter& parameter : model.GetSourceParameters(source)) {

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("name"), parameter.m_name);
			entry->AddField(ibT("required"), ibDataValue::Bool(parameter.m_required));
			entry->AddField(ibT("condition"), ibDataValue::Bool(parameter.m_condition));

			// ⭐ A CLOSED SET, WHEN THE SOURCE DECLARES ONE — the periodicity a
			// turnover rolls up to, and its like. Declared by the source because
			// only the source knows what it accepts; passed on for the same
			// reason, so a caller writes one of these instead of inventing a word
			// that parses and means nothing.
			if (!parameter.m_choices.empty()) {
				std::vector<ibDataValue> choices;
				for (const ibString& choice : parameter.m_choices)
					choices.push_back(ibDataValue::String(choice));
				entry->AddField(ibT("choices"), ibDataValue::Array(choices));
			}

			// ⭐ …AND WHAT IT DECIDES, where the source says so. A list of words answers "which may
			// I write" and not "what will happen", and for `Periodicity` the two are a whole
			// storey apart from the property of the same name.
			if (!parameter.m_description.IsEmpty())
				entry->SetValue(ibT("description"), parameter.m_description);

			parameters.push_back(ibDataValue::Child(entry));
		}

		result.SetValue(ibT("path"), path);
		result.AddField(ibT("fields"), ibDataValue::Array(out));

		// A VIRTUAL TABLE TAKES ARGUMENTS, and a caller that does not know which
		// writes a balance with no date and gets today's by accident.
		if (!parameters.empty())
			result.AddField(ibT("parameters"), ibDataValue::Array(parameters));

		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolQueryFields);

//---------------------------------------------------------------------------
// query_check — folded in from mcpToolQueryCheck.cpp on 2026-09-01: one subject,
// one file. What it checks and why it had to exist is the block below.
//
//
// THE HOLE THIS FILLS, and it was a real one. A query written into a module
// lives inside a STRING, and a string is opaque to the compiler: script_check
// answers "ok" for a module whose query names a table that does not exist,
// because as far as the grammar is concerned the module contains a piece of
// text. So everything else could be verified in place and the query - the part
// most likely to be wrong, and the part hardest to get right from memory -
// could only be verified by running it in front of somebody.
//
// THE CHECK ALREADY EXISTED. It is the gate the constructor passes before it
// opens a stored query: parse, then resolve the names against the application.
// Two calls. Nothing here is new work; what was missing was a door.
//
// TWO FAILURES, AND THEY ARE DIFFERENT. A query may not PARSE - a comma in the
// wrong place - and the engine says where, to the character. Or it may parse
// perfectly and NAME something that is not there: a field renamed, a table
// deleted, a virtual table asked for a column it does not have. The second is
// the one a writer working from memory actually makes, and the one no grammar
// can catch.
//


ibMcpQueryRefusal ibMcpCheckQuery(const ibString& text, const ibMetaData* metaData, ibQueryPackage& package)
{
	ibMcpQueryRefusal refused;
	try {
		ibQueryParser parser;
		// The engine's door: the core parser's refusal is raised as the engine's, so the syntax handler below reads its span.
		try { package = parser.ParsePackage(text); }
		catch (const ibQueryRefusal& refusal) { ibBackendQuerySyntaxException::Raise(refusal); }

		// AGAINST THIS APPLICATION, and said so explicitly. A query in a
		// module sets no scope of its own and still means the tree it lives in;
		// here the tree is named, because a tool is not standing inside one.
		const ibSourceMetaDataScope resolveAgainst(metaData);
		ibQueryLowering::CheckNames(package, std::map<ibString, ibValue>());
	}
	// ⚠ TWO DIFFERENT FAILURES, TWO VARIETIES, TOLD APART BY WHICH ARRIVED. The
	// lowering raises a NAME refusal (the text reads and this application refuses it:
	// a name that is not there, or a rule the names break); the lexer and parser raise
	// a SYNTAX one. Both carry the span, which is the whole value of this branch of the
	// family existing.
	//
	// 🛑 IT USED TO GUESS FROM THE POSITION: 0:0 meant a name, anything else a typo.
	// That held only while an unresolved source had nowhere to point, and the moment
	// the parser began recording a source's span (2026-09-02) the guess inverted —
	// telling an author to hunt for a typo in a query that parses perfectly. The
	// repair the old comment here asked for is the one that was made.
	catch (const ibBackendQueryNameException& e) {
		refused = { ibT("names"), e.GetErrorDescription(), (std::int32_t)e.GetLine(), (std::int32_t)e.GetColumn() };
	}
	catch (const ibBackendQuerySourceException& e) {
		refused = { ibT("syntax"), e.GetErrorDescription(), (std::int32_t)e.GetLine(), (std::int32_t)e.GetColumn() };
	}
	catch (const ibBackendQueryException& e) {
		// Parsed, but names something that is not there. query_sources and
		// query_fields are where the right names come from.
		refused = { ibT("names"), e.GetErrorDescription() };
	}
	catch (const ibCoreException& e) {
		refused = { ibT("engine"), e.GetErrorDescription() };
	}
	return refused;
}

//---------------------------------------------------------------------------
// query_check
//---------------------------------------------------------------------------
class ibMcpToolQueryCheck : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("query_check"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("checking a query against the application");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Read a query the way the engine will: parse it, then resolve every name in it "
			"against this application. A query lives inside a string, so script_check answers 'ok' for a "
			"module whose query names a table that does not exist; module_write and module_patch hold every "
			"query written whole to this same check (`queriesRefused`), and one put together of parts is "
			"asked here, as it comes out.\n"
			"It also answers `composer`: whether a COMPOSER could read this query. That is a "
			"narrower question than `ok`, because a composer reads its query as a nested source "
			"rather than running it as a statement, and a nested source does not carry every word "
			"a statement does - TOTALS is the composer's own to place, with report_level and "
			"report_resource. A JOIN is fine. Its fields are told as a composer and a dynamic list tell "
			"them, and a query whose fields cannot be told is no composer's: `composerNote` says why.\n"
			"A condition on a VIRTUAL TABLE (a balance, turnovers, a slice) by fields its own "
			"parameters take belongs INSIDE the table's brackets - Balance(&At, Warehouse = &W), "
			"BalanceAndTurnovers(&From, &To, , , NOT Account.OffBalance) - so the rows are selected "
			"before the fold instead of the whole register being read and thrown away. Any predicate "
			"is taken there: NOT, OR, IN, IN (SELECT ...), a walk through a reference.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgText() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		ibString text = ArgText().Text(params);
		if (ibString(text).Trim(true).Trim(false).IsEmpty()) {
			refusal = ibMcpText("Nothing to check - pass the query text.");
			return false;
		}

		// Kept: the composer verdict below is read off the AST that was just parsed, rather than off the text — a JOIN
		// inside a string literal is not a join.
		ibQueryPackage package;
		const auto [stage, complaint, line, column] = ibMcpCheckQuery(text, activeMetaData, package);

		result.AddField(ibT("ok"), ibDataValue::Bool(complaint.IsEmpty()));

		if (complaint.IsEmpty()) {

			// ⭐ CAN A COMPOSER READ THIS? A narrower question than `ok`, because a composer reads
			// its author's query as a NESTED SOURCE rather than running it as a statement, and a
			// nested source does not carry every word a statement does.
			//
			// 🛑 JOIN IS NOT ONE OF THEM ANY MORE, and the day it was is worth remembering: a
			// report joining two virtual tables saved, applied, and refused at RUN time with a
			// message about a subquery and a UNION its author had never written (2026-09-09). The
			// query was legitimate; the nested-source road simply built its FROM on one table by
			// hand and had nowhere to put the second. It uses BuildSourceTree now — the statement
			// road's own — so a join in a composer's query is an ordinary query.
			//
			// TOTALS is still the composer's own to place, so it stays here. Asked of the AST, not
			// of the text: the word TOTALS inside a string literal is not one.
			ibString cannot;

			for (const ibQueryAstStatement& statement : package.m_statements) {

				const ibQuerySelectPtr select = statement.m_select;
				if (!select)
					continue;

				if (select->m_hasTotals) {
					cannot = ibMcpText("it carries TOTALS");
					break;
				}
			}

			// ⭐ …AND ITS FIELDS ARE TOLD BY THE DOOR A COMPOSER AND A DYNAMIC LIST ASK — DescribeOutput, the outputs
			// without the read — not by the names alone. They were two roads: the names read, the outputs were not, and a
			// list over the text offered no field and said nothing while this answered `composer: true` (#731).
			ibString untold;
			if (cannot.IsEmpty()) {
				try {
					const ibSourceMetaDataScope resolveAgainst(activeMetaData);
					std::vector<ibQueryLowering::ibQueryOutputColumn> outputs;
					ibQueryLowering::DescribeOutput(package, std::map<ibString, ibValue>(), outputs);
				}
				catch (const ibCoreException& e) {
					untold = e.GetErrorDescription();
				}
			}

			result.AddField(ibT("composer"), ibDataValue::Bool(cannot.IsEmpty() && untold.IsEmpty()));

			if (!cannot.IsEmpty()) {
				result.SetValue(ibT("composerNote"), ibString::Format(
					ibMcpText("Good as a query in a MODULE, but a composer cannot read it: %s, and a "
					  "composer reads its query as a nested source, which does not carry that yet. "
					  "Subtotals over a composer are the composer's own to place - report_level "
					  "groups the rows and report_resource says what each level folds."), cannot));
			}
			else if (!untold.IsEmpty()) {
				result.SetValue(ibT("composerNote"), ibString::Format(
					ibMcpText("Good as a query in a MODULE, but its fields cannot be told, so a composer or a "
					  "dynamic list over it offers none: %s"), untold));
			}

			return true;
		}

		result.SetValue(ibT("stage"), stage);
		result.SetValue(ibT("problem"), complaint);

		// Only when there is one: 0:0 means the engine had nowhere to point, and
		// reporting it as a position sends a reader to the first character.
		if (line > 0 || column > 0) {
			result.AddField(ibT("line"), ibDataValue::Int((std::int64_t)line));
			result.AddField(ibT("column"), ibDataValue::Int((std::int64_t)column));
		}

		// WHICH QUESTION TO ASK NEXT, said rather than left to be guessed. The two
		// failures have different remedies and pointing at the wrong one costs a
		// round trip every time.
		result.SetValue(ibT("nextStep"), stage == ibT("names")
			? ibMcpText("The query reads, and this application refuses it - the problem says why. For "
			    "a name that is not there, query_sources lists what can be read from, query_fields "
			    "what a source has.")
			: ibMcpText("The engine could not read the text at that position."));

		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolQueryCheck);
