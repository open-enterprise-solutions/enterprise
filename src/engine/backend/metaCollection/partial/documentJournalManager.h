#ifndef _DOCUMENT_JOURNAL_MANAGER_H__
#define _DOCUMENT_JOURNAL_MANAGER_H__

#include "documentJournal.h"
#include "commonObjectManager.h"

// `DocumentJournals.<Name>` — the selection of the documents listed, its forms and its templates, and the
// Public methods of the journal's manager module.
class ibValueManagerDataObjectDocumentJournal : public ibValueManagerDataObject {
public:

	ibValueManagerDataObjectDocumentJournal(const ibValueMetaObjectDocumentJournal* metaObject = nullptr) : m_metaObject(metaObject) {
		m_members.Bind(this, &ibValueManagerDataObjectDocumentJournal::FillManagerMethods);
	}
	virtual ~ibValueManagerDataObjectDocumentJournal() {}

	// The journal's own manager module: its Public methods are this manager's too, beside its own verbs.
	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const override { return m_metaObject->GetManagerModule(); }
	virtual const ibValueMetaObjectDocumentJournal* GetMetaObject() const override { return m_metaObject; }

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	void FillManagerMethods(ibMemberTable& helper) const;

protected:
	const ibValueMetaObjectDocumentJournal* m_metaObject;
};

#endif // !_DOCUMENT_JOURNAL_MANAGER_H__
