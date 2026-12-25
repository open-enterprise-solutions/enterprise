#ifndef _DOC_MANAGER_H__
#define _DOC_MANAGER_H__

/////////////////////////////////////////////////////////////////////////////
// Name:        frmserver/docView/docManager.h
// Purpose:     OES doc-manager extension types.
//
//   ibDocManager itself is declared in docView.h next to the wx-fork base
//   it inherits from; the meta-template API (AddDocTemplate(ibClassId,…),
//   OpenForm, FindMetaTemplate, …) is part of that class declaration.
//
//   This header is the home of additional types that complement
//   ibDocManager but don't belong in the wx-fork header — currently the
//   ibMetaDocTemplate class. Includers that only need ibDocManager* and
//   the wx-fork base can stay on docView.h; pull in docManager.h when you
//   need the full ibMetaDocTemplate definition (CLSID accessors).
//
//   Implementation lives in docManager.cpp.
/////////////////////////////////////////////////////////////////////////////

#include "frmserver/docView/docView.h"

// ----------------------------------------------------------------------------
// ibDocTemplate — the wx-fork base template type. Implements the path/ext
// keyed file-template path used by ibDocManager::CreateDocument. Moved out
// of docView.h alongside its meta-template subclass so the fork header
// stays focused on ibDocument / ibView / ibDocManager.
// ----------------------------------------------------------------------------

class FRMSERVER_API ibDocTemplate
{

friend class FRMSERVER_API ibDocManager;
friend class FRMSERVER_API ibDocument;   // DoCreateView - a document's default view

public:
	// What it makes is a class and two functions (wx's CLASSINFO pair): the document's class, which CreateDocument<T>
	// finds the template by, and the functions that make the document and its view - null makes none.
	ibDocTemplate(ibDocManager *manager,
	              const ibString& descr,
	              const ibString& filter,
	              const ibString& dir,
	              const ibString& ext,
	              const ibString& docTypeName,
	              const ibString& viewTypeName,
	              const std::type_index& docType,
	              ibDocument* (*createDocument)(),
	              ibView* (*createView)(),
	              long flags = ibDEFAULT_TEMPLATE_FLAGS);

	virtual ~ibDocTemplate();

	virtual ibDocument *CreateDocument(const ibString& path, long flags = 0);
	virtual ibView *CreateView(ibDocument *doc, long flags = 0);

	virtual bool InitDocument(ibDocument* doc,
	                          const ibString& path,
	                          long flags = 0);

	const ibString& GetDefaultExtension() const { return m_defaultExt; }
	// …in the language of whoever reads it: a manager registers its templates before the login, when nobody's is known, so
	// it is given the words marked (ibTRANSLATE) and they are said here.
	ibString GetDescription() const { return ibGetTranslation(m_description); }
	const ibString& GetDirectory() const { return m_directory; }
	ibDocManager *GetDocumentManager() const { return m_documentManager; }
	void SetDocumentManager(ibDocManager *manager)
		{ m_documentManager = manager; }
	const ibString& GetFileFilter() const { return m_fileFilter; }
	long GetFlags() const { return m_flags; }
	virtual ibString GetViewName() const { return m_viewTypeName; }
	virtual ibString GetDocumentName() const { return m_docTypeName; }

	void SetFileFilter(const ibString& filter) { m_fileFilter = filter; }
	void SetDirectory(const ibString& dir) { m_directory = dir; }
	void SetDescription(const ibString& descr) { m_description = descr; }
	void SetDefaultExtension(const ibString& ext) { m_defaultExt = ext; }
	void SetFlags(long flags) { m_flags = flags; }

	bool IsVisible() const { return (m_flags & ibTEMPLATE_VISIBLE) != 0; }

	// THE PICTURE BY ITS ID — what a client creating a document is sent with each template it may choose from (Max,
	// 2026-10-06), the picture itself asked for by that id (ibBackendPicture::GetServerPicture). An id, not a wxIcon:
	// a wxIcon was made for every template of every session's manager — a wx object on a worker thread — where the
	// client needs a number.
	ibPictureId GetPictureId() const { return m_pictureId; }
	void SetPictureId(const ibPictureId& id) { m_pictureId = id; }

	virtual bool FileMatchesTemplate(const ibString& path);

protected:
	long              m_flags;
	ibString          m_fileFilter;
	ibString          m_directory;
	ibString          m_description;
	ibString          m_defaultExt;
	ibString          m_docTypeName;
	ibString          m_viewTypeName;
	ibDocManager*     m_documentManager;

	std::type_index   m_docType;
	ibDocument*       (*m_createDocument)();
	ibView*           (*m_createView)();

	ibPictureId       m_pictureId = 0;

	virtual ibDocument *DoCreateDocument();
	virtual ibView *DoCreateView();

private:
	ibDocTemplate(const ibDocTemplate&) = delete;
	ibDocTemplate& operator=(const ibDocTemplate&) = delete;
};

// ----------------------------------------------------------------------------
// ibMetaDocTemplate — metadata-aware template subclass.
//
// Holds the OES-side keying that the wx-style file template doesn't have:
// the metaobject CLSID and a per-template GUID.
// Registered through the ibDocManager::AddDocTemplate<TDoc, TView>
// overloads that take ibClassId / ibPictureId.
// Lives in the same m_templates list as plain ibDocTemplate; lookups by CLSID
// iterate that list and dynamic_cast to ibMetaDocTemplate*.
// ----------------------------------------------------------------------------

class FRMSERVER_API ibMetaDocTemplate : public ibDocTemplate
{
public:
	ibMetaDocTemplate(ibDocManager* manager,
	                  const ibString& descr,
	                  const ibString& filter,
	                  const ibString& dir,
	                  const ibString& ext,
	                  const ibString& docTypeName,
	                  const ibString& viewTypeName,
	                  const std::type_index& docType,
	                  ibDocument* (*createDocument)(),
	                  ibView* (*createView)(),
	                  long flags = ibDEFAULT_TEMPLATE_FLAGS);

	virtual bool InitDocument(ibDocument* doc,
	                          const ibString& path,
	                          long flags = 0) override;

	const ibClassId& GetClassId()      const { return m_clsid; }
	void             SetClassId(const ibClassId& clsid) { m_clsid = clsid; }

	const ibGuid&    GetGuidTemplate() const { return m_guidTemplate; }

protected:
	ibClassId   m_clsid;
	ibGuid      m_guidTemplate;
};

#endif // _DOC_MANAGER_H__
