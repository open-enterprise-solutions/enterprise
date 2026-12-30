#ifndef __DATA_COMPOSER_INTERNAL_H__
#define __DATA_COMPOSER_INTERNAL_H__

////////////////////////////////////////////////////////////////////////////
//	The composer's OWN vocabulary — what its aspect files say to each other.
////////////////////////////////////////////////////////////////////////////
//
// ⭐⭐ WHY THIS FILE EXISTS. `dataComposer.h` is included by the whole backend and by the frontend,
// so anything stated there is a promise to every tier and a rebuild for every tier. These functions
// are promises to NOBODY: they are how the composer's own files — the text, the walk, what is shown
// — speak to one another (Max, 2026-08-28: *"why is it declared at all, if it can live in the
// module?"*).
//
// The same shape the query constructor already has (queryConstructorInternal.h): a public header for
// other tiers, an internal one for the aspect files, and nothing of the second reaches the first.

#include "dataComposer.h"

// ⭐ DOES THIS COLUMN ANSWER TO THIS PATH — and the two are NOT spelled the same. A path is what a
// person picked (`Ref.Date`, `Sales.Qty`); the OUTPUT NAME the engine gives it drops a leading
// source qualifier and CONCATENATES the walk (`ibQueryProposedName`): `RefDate`, `Qty`.
bool ibComposerColumnAnswersTo(const ibQueryLowering::ibQueryOutputColumn& oc, const ibString& path);

// A ROW OF THE WALK, READ BY FIELD — what the evaluator is handed as the row (ibCompositionValueOf): a column's name,
// else its alias. Asked by the walk hiding a heading and by the conditional appearance marking a line. `held` - what the
// row has a value of, a heading's (ibDataComposer::HeadingFieldsAt); none, a record, which has every field.
ibCompositionValueOf ibComposerRowValueOf(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema,
                                          const std::vector<ibValue>& row, const std::vector<ibString>* held);

// «CONTAINS» AS THE LIKE PATTERN IT STANDS FOR — `%value%`; a value holding a `%` is the pattern as written (`value%`
// from the start, `%value` at the end — one comparison for every way of looking, Max 2026-11-15), and a `_` typed into
// it is a wildcard either way. One spelling for the row's reading (ibCompositionCompare) and the base's
// (ibBuildFilterCondition), so a list read from the base and the same list filtered in memory select the same rows.
ibString ibComposerContainsPattern(const ibString& value);

// WHAT THE CONDITIONAL APPEARANCE OF AN OUTPUT LOOKS AT — the fields its rules' conditions name, of every storey in
// force: the setting's, the output's, each node's on either axis. Read IN ADDITION to the selection, never in its place.
std::vector<ibString> ibComposerRuleFieldsOf(const ibDataComposer::Output& output,
                                             const ibConditionalAppearanceDescription& setting);

// ONE TABLE, RESOLVED AGAINST WHAT IS IN FORCE ABOVE IT — the whole of the inheritance rule: an
// empty table inherits, an `Auto` row is WHERE the inherited set lands (inside a group, there), and a table
// without one states this node's composition whole. A field named twice keeps its first place.
void ibComposerResolveSelected(std::vector<ibSelectedFieldDescription>& into,
                               const std::vector<ibSelectedFieldDescription>& rows,
                               const std::vector<ibSelectedFieldDescription>& inherited);

// WHAT IS IN FORCE UNDER A NODE, given what was in force above it. The chain is CARRIED by whoever
// walks the tree, never worked out by climbing back up.
std::vector<ibSelectedFieldDescription> ibComposerSelectedUnder(const std::vector<ibSelectedFieldDescription>& above,
                                                                const ibDataComposer::GroupNode& level);

// (IS THIS LEVEL THE RECORDS — asked of the LEVEL: `ibLevelDescription::IsDetailRecords()`. It was
//  a function here for an hour, which made it the composer's opinion about a level rather than a
//  fact about one, and the settings window — which cannot see this header — went on holding its own.)

// WHAT A REPORT READS WHEN NOBODY HAS CHOSEN A FIELD — the fields it groups BY, and nothing else.
std::vector<ibString> ibComposerGroupingFieldsOf(const ibDataComposer::Output& output);

// HOW THE SHOWN COLUMNS HANG — the output's columns (a heading's key and a column nobody shows left out) in the groups
// the shown rows put them in; what no row placed — a figure nobody chose, every column of a star — after them, as
// leaves. Both roads hand it to their driver (ibCompositionOutputInfo::m_columnTree), the base's and the in-memory one.
std::vector<ibCompositionColumnNode> ibComposerColumnTreeOf(const ibCompositionOutputInfo& info,
                                                            const std::vector<ibSelectedFieldDescription>& shown);

#endif
