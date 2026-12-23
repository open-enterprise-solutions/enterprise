#ifndef __SERVER_TREE_APPLICATION_H__
#define __SERVER_TREE_APPLICATION_H__

// THE STUDIO'S TREES, AS THE SERVER HOLDS THEM — the desktop's ibMetaTreeBase and its heirs (designer/mainFrame/
// metaTree), their fill and their watch, copied with their names. The fill writes ROWS instead of wxTreeItems: the
// application's into the studio's frame (ibClientFrameStudio::OnDraw), an external file's into its tab's view;
// they travel as a form's controls do — the first frame whole, then a patch. The client's trees (appstudio) show
// them; what a person does in them comes back as the doors of the tree's schema (ibSchemaMetaData), and the rows follow
// from the metadata, as on the desktop the row followed the stage and never the click.
//
// A row (protocol.h, ibProtocol::ibSchema::ibKind::MetaData): NodeId — its object's id, or below 0 a group row's place among its
// siblings; Title, Picture; Group — the metatype New makes under it; Type — its object's class; Synonym; Position —
// its object's place among its parent's children. The node it is drawn into IS the root row, the metadata's own.
//
// What the desktop's trees did besides is the client's, with the window: the selection, the toolbar, the menu, the
// keys, the clipboard, the search box — a filter over these rows.

#include <memory>
#include <vector>

#include "backend/metadataApplication.h"   // ibMetaDataApplicationBase — what the application's tree shows
#include "core/serialize/dataBuilder.h"   // ibDataNode — its rows, held

#include "frmserver/frmserver.h"

class ibClientFrame;
class ibMetaDocument;

// WHAT EVERY TREE DOES — the watch, the editors it opened, and the three ways a row is made.
class FRMSERVER_API ibMetaTreeBase {
public:

	virtual ~ibMetaTreeBase();

	ibMetaTreeBase(const ibMetaTreeBase&) = delete;
	ibMetaTreeBase& operator=(const ibMetaTreeBase&) = delete;

	// What it shows.
	virtual ibMetaData* GetMetaData() const = 0;

	// ⭐ THE WATCH — the desktop's answers, less the rows: a new form asked its kind, a removed object's editors closed,
	// a renamed one's retitled, and the client told to ask for its frame when the change was not its own.
	virtual void MetaDataChanged();
	virtual void MetaObjectChanged(ibMetaDataNotifier::ibMetaStage stage, ibValueMetaObject* object);

	// THE ROWS, into `root` — the row of what it shows, everything under it. Read from the metadata at the version it
	// stands at, so no stage draws a row: the frame drawn after it does.
	virtual void OnDraw(ibDataNode& root);

protected:

	// A clsid as a row carries it — a decimal: sixty-four bits are past what a JSON number keeps on the far side.
	static ibString ClsidText(const ibClassId& clsid);

	// Drawn for `frame`, whose client it shows to.
	explicit ibMetaTreeBase(ibClientFrame* frame);

	// The ONE place a subscription starts, changes and ends.
	void WatchMetaData(ibMetaData* metaData);

	// A form is asked what kind it is — the desktop's wizard, put to the person as a choice. False when the person
	// refused: the form is not wanted, and it has been taken away again.
	bool AskFormKind(ibValueMetaObject* object);
	// …and a template, the same way, when its owner offers it more than one kind.
	bool AskTemplateKind(ibValueMetaObject* object);

	// The open editors of this client — each re-gathers; those over this metadata close; those over the object and
	// what is under it close (what the row stood for); the one over the object.
	void NotifyDocuments() const;
	void CloseDocuments();
	void EraseItem(const ibValueMetaObject* object);
	ibMetaDocument* GetDocument(ibValueMetaObject* metaObject) const;

	// THE THREE WAYS A ROW IS MADE — a group row for a metatype, a group row that IS a metaobject (a table shows its
	// columns under itself), and a plain object row; and a command, with its sub-commands under it.
	ibDataNode& AppendGroupItem(ibDataNode& parent, const ibClassId& clsid, const ibString& name);
	ibDataNode& AppendGroupItem(ibDataNode& parent, const ibClassId& clsid, ibValueMetaObject* metaObject);
	ibDataNode& AppendItem(ibDataNode& parent, ibValueMetaObject* metaObject);
	void AppendCommandNode(ibDataNode& parent, ibValueMetaObject* command);

	// …and what an object's row offers to open — its context menu, as the desktop's tree asked it of the object
	// (CollectContextMenu): the row's Menu. Every object row has it, the roots too.
	void AppendMenu(ibDataNode& item, ibValueMetaObject* metaObject);

	ibClientFrame* const m_frame;   // borrowed: it outlives the tree

	// The form or template whose kind the person is being asked (AskFormKind, AskTemplateKind) — no row until it is
	// answered.
	const ibValueMetaObject* m_askedObject = nullptr;

private:

	// The fill — the desktop's FillData, InitTree's group rows in it: a row is written whole, with everything under
	// it, before its next sibling, as a row's children are held by value.
	virtual void FillData(ibDataNode& root) = 0;

	// The subscription — declared here, defined in the module; and whose list it is on.
	class ibMetaTreeNotifier* m_notifier = nullptr;
	ibMetaData* m_watched = nullptr;

	// The rows as last filled, and the version of the metadata they were filled at — 0: none.
	ibDataNode   m_rows;
	unsigned int m_rowsVersion = 0;
};

// THE APPLICATION'S TREE — the studio's frame holds it.
class FRMSERVER_API ibApplicationTree : public ibMetaTreeBase {
public:

	// Drawn into `frame`, which holds it.
	explicit ibApplicationTree(ibClientFrame* frame);

	virtual ibMetaDataApplicationBase* GetMetaData() const override { return m_metaData.get(); }

	// What it shows, held while it shows it — and watched from now on.
	bool Load(std::shared_ptr<ibMetaDataApplicationBase> metaData);

	// …and the application's state beside its rows: modified, edited, saved into the base.
	virtual void OnDraw(ibDataNode& root) override;

private:

	virtual void FillData(ibDataNode& root) override;

	// HOW A METAOBJECT UNFOLDS — the one dispatcher, and the kinds it unfolds as.
	void ExpandMetaItem(ibValueMetaObject* metaItem, ibDataNode& item);

	void AddInterfaceItem(ibValueMetaObject* obj, ibDataNode& item);

	void AddCatalogItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddChartOfAccountsItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddDocumentItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddDocumentJournalItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddEnumerationItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddDataToolItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddInformationRegisterItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddAccumulationRegisterItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddCalculationRegisterItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddSequenceItem(ibValueMetaObject* obj, ibDataNode& item);
	void AddHttpServiceItem(ibValueMetaObject* obj, ibDataNode& item);

	// One group of an object, its rows; tables, each a group of its columns; commands, nesting.
	template <typename TArray>
	void AppendObjectGroup(ibDataNode& parent, const ibClassId& groupClsid, const ibString& label, const TArray& objects);
	template <typename TArray>
	void AppendTableGroup(ibDataNode& parent, const ibClassId& tableClsid, const ibString& label, const TArray& tables);
	template <typename TArray>
	void AppendCommandGroup(ibDataNode& parent, const ibString& label, const TArray& commands);

	// IS THIS A TABLE, and what are its columns.
	bool TableColumns(ibValueMetaObject* table, ibClassId& columnClsid, std::vector<ibValueMetaObject*>& columns) const;

	std::shared_ptr<ibMetaDataApplicationBase> m_metaData;   // what it shows, held while it shows it
};

#endif
