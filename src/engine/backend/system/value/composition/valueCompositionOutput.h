#ifndef __VALUE_COMPOSITION_OUTPUT_H__
#define __VALUE_COMPOSITION_OUTPUT_H__

// ---------------------------------------------------------------------------
// WHERE A REPORT IS COMPOSED TO - a value of its own, given the target it writes into:
//
//     report.Compose(New CompositionSpreadsheetOutput(sheet));   // a SpreadsheetDocument
//     report.Compose(New CompositionTableOutput(table));         // a ValueTable, or a ValueTree - the lines by groups
//     out = New CompositionSpreadsheetOutput();  out.SetDocument(sheet);  report.Compose(out);   // …the target given by a verb
//     out = New CompositionTableOutput();  out.SetTable(table);  report.Compose(out);
//     out = New CompositionTableOutput();  out.SetOutput(array);  report.Compose(out);           // …every output of the report
//     out = New CompositionTableOutput();  report.Compose(out);  lines = out.Table;              // …and given none, it makes one
//
// ⭐ WHAT IT MAKES IS AS THE REPORT IS (Max, 2027-01-01): any grouping makes a tree, the detail records alone are a table.
//
// The report knows it is an output and nothing of what stands behind it: another kind of target is another class here
// (Max, 2027-01-01).
// ---------------------------------------------------------------------------

#include "backend/compiler/value.h"
#include "backend/composition/drivers/tableComposeDriver.h"

#include <vector>

class BACKEND_API ibValueCompositionOutput : public ibValueDynamicMembers {
public:

	virtual bool Init() override { return true; }
	virtual bool Init(ibValue** paParams, const long lSizeArray) override;

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;   // SetDocument, SetTable
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;   // IsEmpty
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;                          // Document, Table

	// WAS NOTHING WRITTEN INTO IT — no report yet, or one that found nothing: the heading it prints all the same is no line of it.
	virtual bool IsEmpty() const override { return m_isEmpty; }

	// What the report reads, written into the target. Whether it ran: false - no output of it was there to read.
	virtual bool Compose(class ibValueDataComposition& report) = 0;

protected:

	ibValueCompositionOutput();

	virtual void FillMembers(ibMemberTable& helper) const;   // IsEmpty, after the names each calls its target by; bound in ctor
	// May it be written into - asked as the target is given.
	virtual bool IsTarget(const ibValue& target) const = 0;

	const ibValue& GetTarget() const { return m_target; }   // Undefined - none was given

	bool m_isEmpty = true;   // what the last Compose came to

private:

	void SetTarget(const ibValue& target);

	ibValue m_target;
};

class BACKEND_API ibValueCompositionSpreadsheetOutput : public ibValueCompositionOutput {
public:

	virtual bool Compose(ibValueDataComposition& report) override;

protected:

	virtual void FillMembers(ibMemberTable& helper) const override;
	virtual bool IsTarget(const ibValue& target) const override;
};

class BACKEND_API ibValueCompositionTableOutput : public ibValueCompositionOutput {
public:

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;   // Total
	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;                          // SetTable, SetOutput
	// Table, Output - the one given, each by its own name; given none, what was made last.
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	virtual bool Compose(ibValueDataComposition& report) override;

protected:

	virtual void FillMembers(ibMemberTable& helper) const override;
	virtual bool IsTarget(const ibValue& target) const override;

private:

	enum Func { enSetTable = 0, enSetOutput, enTotal };
	enum Prop { enTable = 0, enOutput };

	std::vector<ibComposedTable> m_tables;   // what was read last, an output each: its line over everything is in no table
	ibValue m_made;                          // …and what was made of it, no target being given
};

#endif // !__VALUE_COMPOSITION_OUTPUT_H__
