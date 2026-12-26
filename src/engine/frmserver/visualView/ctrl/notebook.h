#ifndef _NOTEBOOKS_H__
#define _NOTEBOOKS_H__

#include "window.h"

class ibValueNotebookPage;

//********************************************************************************************
//*                                 define commom clsid									     *
//********************************************************************************************

//SHARED FORM
constexpr ibClassId g_controlNotebookCLSID = control_to_clsid("CT_NTBK");
constexpr ibClassId g_controlNotebookPageCLSID = control_to_clsid("CT_NTPG");

//********************************************************************************************
//*                                 Value Notebook                                           *
//********************************************************************************************

class ibValueNotebook : public ibValueWindow {
	public:

public:

	ibValueNotebook();

	// Just made by the studio with no page: its first page goes on with it (the desktop's).
	virtual void OnCreated(ibVisualHost* host, bool firstCreated) override;
	// The window's state, and the page selected now (ActivePage, by its control id; 0 while no page is shown).
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;

	// Auto: the room there is, both ways.
	virtual int GetAutoStretch(int along) const override { return ibOrientation_Horizontal | ibOrientation_Vertical; }

	// Page — a page picked (Page: its control id); Move — the active page's tab dragged (Position).
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;
	// …Page while something runs on it: its handler, or the form's RefreshDisplay, raised after a page as after any change.
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const override;

	// Its pages.
	virtual bool FilterChild(const ibClassId& clsid) const override { return clsid == g_controlNotebookPageCLSID; }

	//methods
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;       //method call

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

	// THE PAGE SELECTED NOW — the one the user picked while it is still shown, otherwise the first page that
	// is; null while none is. One answer for the frame and for the script's ActivePage(): asked in two places
	// with two rules, a script read null for a page the person was plainly looking at.
	ibValueNotebookPage* GetActivePage() const;

	// A new page at the end of the notebook, built on the host as a control the studio has just made.
	void AddNotebookPage(ibVisualHost* host);

	void FillControlMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

private:

	// The user selected the page with this control id: it becomes the active page, and the form's
	// OnPageChanged handler runs with it. An id that names none of this notebook's pages changes nothing.
	void OnPageChanged(const ibFormId& pageId);

	// The user dragged the active page's tab to this position among the notebook's pages.
	void OnEndDrag(unsigned int position);

	ibValueNotebookPage* m_activePage;
	ibFormId             m_shownPage;  // the page the client shows: the one picked there, or the one it was told
	int                  m_pageVersion = 0;   // another each time it was told one (the State's Version)
	std::vector< ibValueNotebookPage*> m_pageArray;

	ibPropertyCategory* m_categoryNotebook = ibPropertyObject::CreatePropertyCategory(ibT("Pages"), _("Pages"));
	ibPropertyEnum<ibValueEnumOrientNotebookPage>* m_propertyOrient = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumOrientNotebookPage>>(m_categoryNotebook, ibT("OrientPage"), _("Orient page"),
		_("Where the page tabs are drawn: above the pages (the default), below them, or nowhere - then the notebook is a panel: only the active page shows, and code switches it (SetActivePage)."),
		ibTabLocation_Top);
	ibPropertyCategory* m_categoryEvent = ibPropertyObject::CreatePropertyCategory(ibT("Event"), _("Event"));
	ibEventControl* m_eventOnPageChanged = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnPageChanged"), _("Page changed"), std::vector<ibString>{ ibT("Page") });

	friend class ibValueNotebookPage;
};

class ibValueNotebookPage : public ibValueControl {
	public:

public:

	///////////////////////////////////////////////////////////////////////

	ibValueNotebook* GetOwner() const { return m_parent->ConvertToType<ibValueNotebook>(); }

	///////////////////////////////////////////////////////////////////////

	ibValueNotebookPage();

	//get title
	virtual ibString GetControlTitle() const {
		if (!m_propertyTitle->IsEmptyProperty())
			return _("Page item: ") + m_propertyTitle->GetValueAsTranslateString();
		return _("Page item: ") + _("<empty caption>");
	}

	// Whether the page is on the notebook, and what its tab carries: the title in the user's language
	// unless the tab is a picture only, the picture unless it is text only (Representation).
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;

	// What it holds is laid out along its Orient.
	virtual ibOrientation GetOrient() const override { return m_propertyOrient->GetValueAsEnum(); }

	// Picked out: the notebook brings this page up, as the window's did.
	virtual void OnSelected(ibVisualHost* host) override;

	virtual bool CanDeleteControl() const;
	// What its sizer lays out.
	virtual bool FilterChild(const ibClassId& clsid) const override { return IsPlaceableControl(clsid); }

	virtual int GetComponentType() const { return COMPONENT_TYPE_WINDOW; }

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//load & save object in control 
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

	// On the notebook: its own Visible, and available by the feature options of this base — a page they
	// switch off is off the notebook the way an invisible one is. Asked by the page and by its notebook.
	virtual bool IsVisible() const override { return m_propertyVisible->GetValueAsBoolean() && IsAvailable(); }

private:

	ibPropertyCategory* m_categoryPage = ibPropertyObject::CreatePropertyCategory(ibT("Page"), _("Page"));
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryPage, ibT("Title"), _("Title"),
		_("The text on the page's tab. Can be written per language and changed from code while the form is open."), ibT("New page"));
	ibPropertyBoolean* m_propertyVisible = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryPage, ibT("Visible"), _("Visible"),
		_("Whether the page's tab is shown. A hidden page keeps its controls and their data and can be shown again from code."), true);
	ibPropertyEnum<ibValueEnumRepresentation>* m_propertyRepresentation = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumRepresentation>>(m_categoryPage, ibT("Representation"), _("Representation"),
		_("What the page's tab shows: text, picture, or both. Auto: the title and the picture, whichever are set."),
		ibRepresentation::ibRepresentation_Auto);
	ibPropertyPicture* m_propertyPicture = ibPropertyObject::CreateProperty<ibPropertyPicture>(m_categoryPage, ibT("Picture"), _("Picture"),
		_("The icon on the page's tab, beside or instead of the title (see Representation)."));
	ibPropertyCategory* m_categorySizer = ibPropertyObject::CreatePropertyCategory(ibT("Sizer"), _("Sizer"));
	ibPropertyEnum<ibValueEnumOrient>* m_propertyOrient = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumOrient>>(m_categorySizer, ibT("Orient"), _("Orient"),
		_("How the page lays out the controls placed on it: vertically (the default, one under another) or horizontally (side by side)."),
		ibOrientation_Vertical);

	friend class ibValueNotebook;
};

#endif 
