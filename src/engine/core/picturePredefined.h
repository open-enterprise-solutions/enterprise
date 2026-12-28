#ifndef _CORE_PICTURE_PREDEFINED_H__
#define _CORE_PICTURE_PREDEFINED_H__

#include "core/core.h"   // ibPictureId
#include "core/clsid.h"

//*******************************************************************************
//*                          define common pic							        *
//*******************************************************************************

//COMMON PICTURES
constexpr ibPictureId g_picStructureCLSID = picture_to_clsid("PC_STRCT");
constexpr ibPictureId g_picErrorCLSID = picture_to_clsid("PC_ERROR");

constexpr ibPictureId g_picCloseFormCLSID = picture_to_clsid("PC_CLOSE");
constexpr ibPictureId g_picUpdateFormCLSID = picture_to_clsid("PC_REFRE");
constexpr ibPictureId g_picHelpFormCLSID = picture_to_clsid("PC_HELP");

constexpr ibPictureId g_picChangeFormCLSID = picture_to_clsid("PC_CHAGF");

constexpr ibPictureId g_picAddCLSID = picture_to_clsid("PC_ADDVL");
constexpr ibPictureId g_picEditCLSID = picture_to_clsid("PC_EDITV");
constexpr ibPictureId g_picCopyCLSID = picture_to_clsid("PC_COPYV");
constexpr ibPictureId g_picDeleteCLSID = picture_to_clsid("PC_DELVL");

constexpr ibPictureId g_picAddFolderCLSID = picture_to_clsid("PC_ADDFV");
constexpr ibPictureId g_picSelectCLSID = picture_to_clsid("PC_SELVL");

// THE COMPOSER'S FOUR VERBS, each with a picture of its own. Three of them used to borrow: compose took
// the document's Generate, settings took Structure, and VARIANTS AND RESTORE SHARED THE SELECT TICK —
// two different questions under one picture, which is what a bar of ticks reads as (Max, 2026-09-25:
// "it looks unrelated"). Borrowing is what made repainting impossible: Select is pressed in a dozen
// other places and means "take this one".
//
// Compose is the green run-triangle and the rows it produces; settings is a gear; variants are three arrangements
// with one taken; restore is the arrow OUT of the store, the mirror of Save's arrow into it.
constexpr ibPictureId g_picComposeCLSID = picture_to_clsid("PC_CMPSE");
constexpr ibPictureId g_picComposerSettingsCLSID = picture_to_clsid("PC_CMSET");
constexpr ibPictureId g_picVariantsCLSID = picture_to_clsid("PC_VARNT");
constexpr ibPictureId g_picRestoreSettingsCLSID = picture_to_clsid("PC_RSTOR");
// …and its twin, an id of its own: saving a setting is saving, and it is drawn as Save is (picturePredefined.cpp).
constexpr ibPictureId g_picSaveSettingsCLSID = picture_to_clsid("PC_SVSET");

constexpr ibPictureId g_picFilterCLSID = picture_to_clsid("PC_FLTER");
constexpr ibPictureId g_picFilterSetCLSID = picture_to_clsid("PC_FLTES");
constexpr ibPictureId g_picFilterClearCLSID = picture_to_clsid("PC_FLTEC");

// THE ROW-ORDER VERBS — move a row by hand, or order every row by one column. Only a table that OWNS
// its rows has them (a RAM table); a cursor's order comes from the read, and there is nothing to move.
constexpr ibPictureId g_picMoveUpCLSID = picture_to_clsid("PC_MVEUP");
constexpr ibPictureId g_picMoveDownCLSID = picture_to_clsid("PC_MVEDN");
constexpr ibPictureId g_picSortAscCLSID = picture_to_clsid("PC_SRTAS");
constexpr ibPictureId g_picSortDescCLSID = picture_to_clsid("PC_SRTDS");

constexpr ibPictureId g_picCloneCLSID = picture_to_clsid("PC_CLONE");
constexpr ibPictureId g_picSaveCLSID = picture_to_clsid("PC_SAVE");
constexpr ibPictureId g_picPostCLSID = picture_to_clsid("PC_POST");
constexpr ibPictureId g_picMarkAsDeleteCLSID = picture_to_clsid("PC_MDEL");
constexpr ibPictureId g_picGenerateCLSID = picture_to_clsid("PC_GENTE");
// RUN A SCHEDULED JOB NOW — an alarm clock, not the posting tick: what the button does is start
// unattended work ahead of its schedule, and borrowing Post's picture would say "this records
// something", which it does not.
constexpr ibPictureId g_picExecuteJobCLSID = picture_to_clsid("PC_JOBRN");
constexpr ibPictureId g_picPrintCLSID = picture_to_clsid("PC_PRINT");
constexpr ibPictureId g_picHierarchyCLSID = picture_to_clsid("PC_HRCHY");
// AN EVENT — a lightning bolt: what an event is shown with, in an event handler's Event list and on the
// event rows of the object inspector.
constexpr ibPictureId g_picEventCLSID = picture_to_clsid("PC_EVENT");

constexpr ibPictureId g_picUserCLSID = picture_to_clsid("PC_USER");
constexpr ibPictureId g_picUserActiveCLSID = picture_to_clsid("PC_USRAC");
constexpr ibPictureId g_picUserListCLSID = picture_to_clsid("PC_USRLS");

constexpr ibPictureId g_picAuthenticationCLSID = picture_to_clsid("PC_ATTON");

// The start page — the tab, the studio's workspace editor and its menu item.
constexpr ibPictureId g_picHomePageCLSID = picture_to_clsid("PC_HOMEP");

// The assistant — its tab and its menu item. One window, one icon.
constexpr ibPictureId g_picAssistantCLSID = picture_to_clsid("PC_ASSIS");

// THE ROW'S STATE — what a list's first column shows at its left (ibDataViewModel::GetRowPicture). Chosen by
// the row's own kind from its cells: a catalog's or a chart's record and its group (each marked for deletion or
// not), a document (posted, not, marked for deletion), a register's record (active, or the same greyed).
constexpr ibPictureId g_picRowItemCLSID = picture_to_clsid("PC_ROWITEM");
constexpr ibPictureId g_picRowItemDeletedCLSID = picture_to_clsid("PC_ROWITEMDEL");
constexpr ibPictureId g_picRowFolderCLSID = picture_to_clsid("PC_ROWFOLDER");
constexpr ibPictureId g_picRowFolderDeletedCLSID = picture_to_clsid("PC_ROWFOLDERDEL");
constexpr ibPictureId g_picRowDocumentCLSID = picture_to_clsid("PC_ROWDOC");
constexpr ibPictureId g_picRowDocumentPostedCLSID = picture_to_clsid("PC_ROWDOCPOST");
constexpr ibPictureId g_picRowDocumentDeletedCLSID = picture_to_clsid("PC_ROWDOCDEL");
constexpr ibPictureId g_picRowRecordCLSID = picture_to_clsid("PC_ROWREC");
constexpr ibPictureId g_picRowRecordInactiveCLSID = picture_to_clsid("PC_ROWRECOFF");

// THE COMMAND BAR AND ITS COMMAND — what a form editor's "Command interface" node and the commands under it are shown
// with (the desktop drew them with its toolbar's and tool's class pictures).
constexpr ibPictureId g_picCommandBarCLSID = picture_to_clsid("PC_CMDBAR");
constexpr ibPictureId g_picCommandBarItemCLSID = picture_to_clsid("PC_CMDITEM");

// THE PLATFORM'S OWN COMMAND GROUPS — what a command's Group list and a section's page show each with
// (ibCommandGroupPicture), the navigation panel's two and the actions panel's three.
constexpr ibPictureId g_picCommandGroupImportantCLSID = picture_to_clsid("PC_CMDGRPIMP");
constexpr ibPictureId g_picCommandGroupNormalCLSID = picture_to_clsid("PC_CMDGRPNRM");
constexpr ibPictureId g_picCommandGroupCreateCLSID = picture_to_clsid("PC_CMDGRPNEW");
constexpr ibPictureId g_picCommandGroupReportsCLSID = picture_to_clsid("PC_CMDGRPREP");
constexpr ibPictureId g_picCommandGroupServiceCLSID = picture_to_clsid("PC_CMDGRPSRV");

// WHAT AN APPLICATION IS MADE OF, AS MORE THAN ONE PLACE SHOWS IT — one drawing, asked for by its id wherever it is
// shown: the application (its root, and the launcher's studio), a report (the metaobject, and the Reports command
// group), a table (a tabular section, and a value table), a translation (a language, and the code editor's translation
// constructor), a value, a resource (the metaobject, and a settings window's field on the desktop).
constexpr ibPictureId g_picApplicationCLSID = picture_to_clsid("PC_APP");
constexpr ibPictureId g_picReportCLSID = picture_to_clsid("PC_REPORT");
constexpr ibPictureId g_picTableCLSID = picture_to_clsid("PC_TABLE");
constexpr ibPictureId g_picTranslationCLSID = picture_to_clsid("PC_TRANSL");
constexpr ibPictureId g_picValueCLSID = picture_to_clsid("PC_VALUE");
constexpr ibPictureId g_picResourceCLSID = picture_to_clsid("PC_RESOURCE");

// THE STOCK PICTURES — wx's stock ids (wxART_NEW, wxART_UNDO, …) as the desktop draws them: its menus, its toolbar, its
// lists and message boxes ask wx (deskgui's ibStockArtProvider answers from here), a server names them by these ids
// (a document command's, ibDocCommandInfo), a browser draws them by the same. One copy for every client. Those drawn
// as a picture above are that one — Delete, Edit, Error, Save, MoveUp, MoveDown; a stock id of another meaning keeps an
// id of its own, though it is drawn alike (ClipboardCopy as Clone, TickMark as Select): one drawing, two ids, so either
// can be drawn anew alone.
constexpr ibPictureId g_picNewCLSID = picture_to_clsid("PC_NEW");
constexpr ibPictureId g_picOpenCLSID = picture_to_clsid("PC_OPEN");
constexpr ibPictureId g_picSaveAsCLSID = picture_to_clsid("PC_SAVEAS");
constexpr ibPictureId g_picQuitCLSID = picture_to_clsid("PC_QUIT");
constexpr ibPictureId g_picUndoCLSID = picture_to_clsid("PC_UNDO");
constexpr ibPictureId g_picRedoCLSID = picture_to_clsid("PC_REDO");
constexpr ibPictureId g_picCutCLSID = picture_to_clsid("PC_CUT");
constexpr ibPictureId g_picClipboardCopyCLSID = picture_to_clsid("PC_CLPCOPY");
constexpr ibPictureId g_picPasteCLSID = picture_to_clsid("PC_PASTE");
constexpr ibPictureId g_picFindCLSID = picture_to_clsid("PC_FIND");
constexpr ibPictureId g_picFindCancelCLSID = picture_to_clsid("PC_FINDC");
constexpr ibPictureId g_picGoBackCLSID = picture_to_clsid("PC_GOBACK");
constexpr ibPictureId g_picGoForwardCLSID = picture_to_clsid("PC_GOFWD");
constexpr ibPictureId g_picGotoFirstCLSID = picture_to_clsid("PC_GOTOFIRST");
constexpr ibPictureId g_picGotoLastCLSID = picture_to_clsid("PC_GOTOLAST");
constexpr ibPictureId g_picGoDirUpCLSID = picture_to_clsid("PC_GODIRUP");
constexpr ibPictureId g_picPlusCLSID = picture_to_clsid("PC_PLUS");
constexpr ibPictureId g_picMinusCLSID = picture_to_clsid("PC_MINUS");
constexpr ibPictureId g_picFileCLSID = picture_to_clsid("PC_FILE");
constexpr ibPictureId g_picFolderCLSID = picture_to_clsid("PC_FOLDER");
constexpr ibPictureId g_picListViewCLSID = picture_to_clsid("PC_LISTVIEW");
constexpr ibPictureId g_picReportViewCLSID = picture_to_clsid("PC_REPORTVIEW");
constexpr ibPictureId g_picFullScreenCLSID = picture_to_clsid("PC_FULLSCREEN");
constexpr ibPictureId g_picHelpBookCLSID = picture_to_clsid("PC_HELPBOOK");
constexpr ibPictureId g_picHelpSettingsCLSID = picture_to_clsid("PC_HELPSET");
constexpr ibPictureId g_picTickMarkCLSID = picture_to_clsid("PC_TICK");
constexpr ibPictureId g_picStopCLSID = picture_to_clsid("PC_STOP");
constexpr ibPictureId g_picMissingImageCLSID = picture_to_clsid("PC_MISSING");
constexpr ibPictureId g_picWarningCLSID = picture_to_clsid("PC_WARNING");
constexpr ibPictureId g_picInformationCLSID = picture_to_clsid("PC_INFO");
constexpr ibPictureId g_picQuestionCLSID = picture_to_clsid("PC_QUESTION");
constexpr ibPictureId g_picTipCLSID = picture_to_clsid("PC_TIP");

// THE SETTINGS WINDOWS' TABS, a list's and a report's — the sort, the reader's parameters, the fields shown, the conditional
// appearance (a format's constructor); the filter, the grouping and the other settings are pictures above.
constexpr ibPictureId g_picSortCLSID = picture_to_clsid("PC_SORT");
constexpr ibPictureId g_picParametersCLSID = picture_to_clsid("PC_PARAMS");
constexpr ibPictureId g_picSelectedFieldsCLSID = picture_to_clsid("PC_SELFLD");
constexpr ibPictureId g_picFormatConstructorCLSID = picture_to_clsid("PC_FMTCTR");

// THE WINDOW'S OWN: its output's tab; a sheet's tools — the cells made one, the grid's lines, the labels round it, the rows and
// the columns kept in view.
constexpr ibPictureId g_picMessageCLSID = picture_to_clsid("PC_MESSAGE");
constexpr ibPictureId g_picMergeCellsCLSID = picture_to_clsid("PC_MERGE");
constexpr ibPictureId g_picShowCellsCLSID = picture_to_clsid("PC_SHCELL");
constexpr ibPictureId g_picShowHeadersCLSID = picture_to_clsid("PC_SHHEAD");
constexpr ibPictureId g_picFreezeCLSID = picture_to_clsid("PC_FREEZE");

// THE FIELD'S BUTTONS — inside its frame after the text: DropDown drops its list (a chevron), Select picks a value (three
// dots), Open opens it (a magnifying glass), Clear empties it (a cross). Drawn as pictures, not as characters of a font,
// fitted to the button wherever it stands: the desktop's field and its inspector's cells (ibTextCtrl::GetButtonBitmap),
// a browser's (textEditor.js). Their own ids, though a glass is Find's and a cross is Delete's: what a field's button
// means is not those.
constexpr ibPictureId g_picDropDownButtonCLSID = picture_to_clsid("PC_DROPBTN");
constexpr ibPictureId g_picSelectButtonCLSID = picture_to_clsid("PC_SELBTN");
constexpr ibPictureId g_picOpenButtonCLSID = picture_to_clsid("PC_OPENBTN");
constexpr ibPictureId g_picClearButtonCLSID = picture_to_clsid("PC_CLRBTN");

#endif 
