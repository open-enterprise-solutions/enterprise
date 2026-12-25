#ifndef _KIND_SELECTOR_H__
#define _KIND_SELECTOR_H__

#include <vector>

#include "core/clsid.h"
#include "core/fstring.h"

class ibMetaData;
class ibValueMetaObject;

// THE KIND OF AN OBJECT ABOUT TO BE MADE — a form's, as the old desktop's ibDialogSelectTypeForm asked it, and a
// template's (2026-11-03); its window the client's (frmclient/win/dlgs/kindSelector): the kinds and the names they give
// are sent (ibProtocol::ibRequest::ibKind::ObjectKind), and the kind chosen comes back with the Name, Synonym and Comment
// the person typed. Nothing is made yet: the person's Create asks, and makes what was answered (ibSchemaMetaData).
class ibDialogSelectKind {
public:

	// For an object of this class, under this parent.
	ibDialogSelectKind(ibMetaData* metaData, const ibClassId& clsid, ibValueMetaObject* parent, const ibString& caption);

	// A kind offered — the stem of the name the object takes with it, what the person reads, and its id.
	void AppendKind(const ibString& name, const ibString& label, int id);

	// The kind chosen — a generic form's is wxNOT_FOUND (defaultFormType); false — cancelled, or nobody to ask.
	bool ShowModal(int& chosen);

	// …and what the person called it.
	const ibString& GetName() const { return m_name; }
	const ibString& GetSynonym() const { return m_synonym; }
	const ibString& GetComment() const { return m_comment; }

private:

	struct ibChoiceData {
		ibString m_name;
		ibString m_label;
		int      m_value;
		ibChoiceData(const ibString& name, const ibString& label, int val) : m_name(name), m_label(label), m_value(val) {}
	};

	ibMetaData*        m_metaData;
	ibClassId          m_clsid;
	ibValueMetaObject* m_parent;
	ibString           m_caption;

	ibString m_name;
	ibString m_synonym;
	ibString m_comment;

	std::vector<ibChoiceData> m_listChoice;
};

#endif
