#ifndef _CORE_PICTURE_PREDEFINED_H__
#define _CORE_PICTURE_PREDEFINED_H__

#include "core/core.h"   // ibPictureID
#include "core/clsid.h"

//*******************************************************************************
//*                          define common pic							        *
//*******************************************************************************

//COMMON PICTURES
constexpr ibPictureID g_picStructureCLSID = picture_to_clsid("PC_STRCT");
constexpr ibPictureID g_picErrorCLSID = picture_to_clsid("PC_ERROR");

constexpr ibPictureID g_picCloseFormCLSID = picture_to_clsid("PC_CLOSE");
constexpr ibPictureID g_picUpdateFormCLSID = picture_to_clsid("PC_REFRE");
constexpr ibPictureID g_picHelpFormCLSID = picture_to_clsid("PC_HELP");

constexpr ibPictureID g_picChangeFormCLSID = picture_to_clsid("PC_CHAGF");

constexpr ibPictureID g_picAddCLSID = picture_to_clsid("PC_ADDVL");
constexpr ibPictureID g_picEditCLSID = picture_to_clsid("PC_EDITV");
constexpr ibPictureID g_picCopyCLSID = picture_to_clsid("PC_COPYV");
constexpr ibPictureID g_picDeleteCLSID = picture_to_clsid("PC_DELVL");

constexpr ibPictureID g_picAddFolderCLSID = picture_to_clsid("PC_ADDFV");
constexpr ibPictureID g_picSelectCLSID = picture_to_clsid("PC_SELVL");

// THE COMPOSER'S FOUR VERBS, each with a picture of its own. Three of them used to borrow: compose took
// the document's Generate, settings took Structure, and VARIANTS AND RESTORE SHARED THE SELECT TICK —
// two different questions under one picture, which is what a bar of ticks reads as (Max, 2026-09-25:
// "it looks unrelated"). Borrowing is what made repainting impossible: Select is pressed in a dozen
// other places and means "take this one".
//
// Compose is the green run-triangle and the rows it produces; settings is a gear; variants are three arrangements
// with one taken; restore is the arrow OUT of the store, the mirror of Save's arrow into it.
constexpr ibPictureID g_picComposeCLSID = picture_to_clsid("PC_CMPSE");
constexpr ibPictureID g_picComposerSettingsCLSID = picture_to_clsid("PC_CMSET");
constexpr ibPictureID g_picVariantsCLSID = picture_to_clsid("PC_VARNT");
constexpr ibPictureID g_picRestoreSettingsCLSID = picture_to_clsid("PC_RSTOR");
// …and its twin, an id of its own: saving a setting is saving, and it is drawn as Save is (picturePredefined.cpp).
constexpr ibPictureID g_picSaveSettingsCLSID = picture_to_clsid("PC_SVSET");

constexpr ibPictureID g_picFilterCLSID = picture_to_clsid("PC_FLTER");
constexpr ibPictureID g_picFilterSetCLSID = picture_to_clsid("PC_FLTES");
constexpr ibPictureID g_picFilterClearCLSID = picture_to_clsid("PC_FLTEC");

// THE ROW-ORDER VERBS — move a row by hand, or order every row by one column. Only a table that OWNS
// its rows has them (a RAM table); a cursor's order comes from the read, and there is nothing to move.
constexpr ibPictureID g_picMoveUpCLSID = picture_to_clsid("PC_MVEUP");
constexpr ibPictureID g_picMoveDownCLSID = picture_to_clsid("PC_MVEDN");
constexpr ibPictureID g_picSortAscCLSID = picture_to_clsid("PC_SRTAS");
constexpr ibPictureID g_picSortDescCLSID = picture_to_clsid("PC_SRTDS");

constexpr ibPictureID g_picCloneCLSID = picture_to_clsid("PC_CLONE");
constexpr ibPictureID g_picSaveCLSID = picture_to_clsid("PC_SAVE");
constexpr ibPictureID g_picPostCLSID = picture_to_clsid("PC_POST");
constexpr ibPictureID g_picMarkAsDeleteCLSID = picture_to_clsid("PC_MDEL");
constexpr ibPictureID g_picGenerateCLSID = picture_to_clsid("PC_GENTE");
// RUN A SCHEDULED JOB NOW — an alarm clock, not the posting tick: what the button does is start
// unattended work ahead of its schedule, and borrowing Post's picture would say "this records
// something", which it does not.
constexpr ibPictureID g_picExecuteJobCLSID = picture_to_clsid("PC_JOBRN");
constexpr ibPictureID g_picPrintCLSID = picture_to_clsid("PC_PRINT");
constexpr ibPictureID g_picHierarchyCLSID = picture_to_clsid("PC_HRCHY");
// AN EVENT — a lightning bolt: what an event is shown with, in an event handler's Event list and on the
// event rows of the object inspector.
constexpr ibPictureID g_picEventCLSID = picture_to_clsid("PC_EVENT");

constexpr ibPictureID g_picUserCLSID = picture_to_clsid("PC_USER");
constexpr ibPictureID g_picUserActiveCLSID = picture_to_clsid("PC_USRAC");
constexpr ibPictureID g_picUserListCLSID = picture_to_clsid("PC_USRLS");

constexpr ibPictureID g_picAuthenticationCLSID = picture_to_clsid("PC_ATTON");

// The start page — the tab, the studio's workspace editor and its menu item.
constexpr ibPictureID g_picHomePageCLSID = picture_to_clsid("PC_HOMEP");

// The assistant — its tab and its menu item. One window, one icon.
constexpr ibPictureID g_picAssistantCLSID = picture_to_clsid("PC_ASSIS");

// THE ROW'S STATE — what a list's first column shows at its left (ibDataViewModel::GetRowPicture). Chosen by
// the row's own kind from its cells: a catalog's or a chart's record and its group (each marked for deletion or
// not), a document (posted, not, marked for deletion), a register's record (active, or the same greyed).
constexpr ibPictureID g_picRowItemCLSID = picture_to_clsid("PC_ROWITEM");
constexpr ibPictureID g_picRowItemDeletedCLSID = picture_to_clsid("PC_ROWITEMDEL");
constexpr ibPictureID g_picRowFolderCLSID = picture_to_clsid("PC_ROWFOLDER");
constexpr ibPictureID g_picRowFolderDeletedCLSID = picture_to_clsid("PC_ROWFOLDERDEL");
constexpr ibPictureID g_picRowDocumentCLSID = picture_to_clsid("PC_ROWDOC");
constexpr ibPictureID g_picRowDocumentPostedCLSID = picture_to_clsid("PC_ROWDOCPOST");
constexpr ibPictureID g_picRowDocumentDeletedCLSID = picture_to_clsid("PC_ROWDOCDEL");
constexpr ibPictureID g_picRowRecordCLSID = picture_to_clsid("PC_ROWREC");
constexpr ibPictureID g_picRowRecordInactiveCLSID = picture_to_clsid("PC_ROWRECOFF");

// THE COMMAND BAR AND ITS COMMAND — what a form editor's "Command interface" node and the commands under it are shown
// with (the desktop drew them with its toolbar's and tool's class pictures).
constexpr ibPictureID g_picCommandBarCLSID = picture_to_clsid("PC_CMDBAR");
constexpr ibPictureID g_picCommandBarItemCLSID = picture_to_clsid("PC_CMDITEM");

// THE PLATFORM'S OWN COMMAND GROUPS — what a command's Group list and a section's page show each with
// (ibCommandGroupPicture), the navigation panel's two and the actions panel's three.
constexpr ibPictureID g_picCommandGroupImportantCLSID = picture_to_clsid("PC_CMDGRPIMP");
constexpr ibPictureID g_picCommandGroupNormalCLSID = picture_to_clsid("PC_CMDGRPNRM");
constexpr ibPictureID g_picCommandGroupCreateCLSID = picture_to_clsid("PC_CMDGRPNEW");
constexpr ibPictureID g_picCommandGroupReportsCLSID = picture_to_clsid("PC_CMDGRPREP");
constexpr ibPictureID g_picCommandGroupServiceCLSID = picture_to_clsid("PC_CMDGRPSRV");

// WHAT AN APPLICATION IS MADE OF, AS MORE THAN ONE PLACE SHOWS IT — one drawing, asked for by its id wherever it is
// shown: the application (its root, and the launcher's studio), a report (the metaobject, and the Reports command
// group), a table (a tabular section, and a value table), a translation (a language, and the code editor's translation
// constructor), a value, a resource (the metaobject, and a settings window's field on the desktop).
constexpr ibPictureID g_picApplicationCLSID = picture_to_clsid("PC_APP");
constexpr ibPictureID g_picReportCLSID = picture_to_clsid("PC_REPORT");
constexpr ibPictureID g_picTableCLSID = picture_to_clsid("PC_TABLE");
constexpr ibPictureID g_picTranslationCLSID = picture_to_clsid("PC_TRANSL");
constexpr ibPictureID g_picValueCLSID = picture_to_clsid("PC_VALUE");
constexpr ibPictureID g_picResourceCLSID = picture_to_clsid("PC_RESOURCE");

// THE STOCK PICTURES — wx's stock ids (wxART_NEW, wxART_UNDO, …) as the desktop draws them: its menus, its toolbar, its
// lists and message boxes ask wx (deskgui's ibStockArtProvider answers from here), a server names them by these ids
// (a document command's, ibDocCommandInfo), a browser draws them by the same. One copy for every client. Those drawn
// as a picture above are that one — Delete, Edit, Error, Save, MoveUp, MoveDown; a stock id of another meaning keeps an
// id of its own, though it is drawn alike (ClipboardCopy as Clone, TickMark as Select): one drawing, two ids, so either
// can be drawn anew alone.
constexpr ibPictureID g_picNewCLSID = picture_to_clsid("PC_NEW");
constexpr ibPictureID g_picOpenCLSID = picture_to_clsid("PC_OPEN");
constexpr ibPictureID g_picSaveAsCLSID = picture_to_clsid("PC_SAVEAS");
constexpr ibPictureID g_picQuitCLSID = picture_to_clsid("PC_QUIT");
constexpr ibPictureID g_picUndoCLSID = picture_to_clsid("PC_UNDO");
constexpr ibPictureID g_picRedoCLSID = picture_to_clsid("PC_REDO");
constexpr ibPictureID g_picCutCLSID = picture_to_clsid("PC_CUT");
constexpr ibPictureID g_picClipboardCopyCLSID = picture_to_clsid("PC_CLPCOPY");
constexpr ibPictureID g_picPasteCLSID = picture_to_clsid("PC_PASTE");
constexpr ibPictureID g_picFindCLSID = picture_to_clsid("PC_FIND");
constexpr ibPictureID g_picFindCancelCLSID = picture_to_clsid("PC_FINDC");
constexpr ibPictureID g_picGoBackCLSID = picture_to_clsid("PC_GOBACK");
constexpr ibPictureID g_picGoForwardCLSID = picture_to_clsid("PC_GOFWD");
constexpr ibPictureID g_picGotoFirstCLSID = picture_to_clsid("PC_GOTOFIRST");
constexpr ibPictureID g_picGotoLastCLSID = picture_to_clsid("PC_GOTOLAST");
constexpr ibPictureID g_picGoDirUpCLSID = picture_to_clsid("PC_GODIRUP");
constexpr ibPictureID g_picPlusCLSID = picture_to_clsid("PC_PLUS");
constexpr ibPictureID g_picMinusCLSID = picture_to_clsid("PC_MINUS");
constexpr ibPictureID g_picFileCLSID = picture_to_clsid("PC_FILE");
constexpr ibPictureID g_picFolderCLSID = picture_to_clsid("PC_FOLDER");
constexpr ibPictureID g_picListViewCLSID = picture_to_clsid("PC_LISTVIEW");
constexpr ibPictureID g_picReportViewCLSID = picture_to_clsid("PC_REPORTVIEW");
constexpr ibPictureID g_picFullScreenCLSID = picture_to_clsid("PC_FULLSCREEN");
constexpr ibPictureID g_picHelpBookCLSID = picture_to_clsid("PC_HELPBOOK");
constexpr ibPictureID g_picHelpSettingsCLSID = picture_to_clsid("PC_HELPSET");
constexpr ibPictureID g_picTickMarkCLSID = picture_to_clsid("PC_TICK");
constexpr ibPictureID g_picStopCLSID = picture_to_clsid("PC_STOP");
constexpr ibPictureID g_picMissingImageCLSID = picture_to_clsid("PC_MISSING");
constexpr ibPictureID g_picWarningCLSID = picture_to_clsid("PC_WARNING");
constexpr ibPictureID g_picInformationCLSID = picture_to_clsid("PC_INFO");
constexpr ibPictureID g_picQuestionCLSID = picture_to_clsid("PC_QUESTION");
constexpr ibPictureID g_picTipCLSID = picture_to_clsid("PC_TIP");

// THE FIELD'S BUTTONS — inside its frame after the text: DropDown drops its list (a chevron), Select picks a value (three
// dots), Open opens it (a magnifying glass), Clear empties it (a cross). Drawn as pictures, not as characters of a font,
// fitted to the button wherever it stands: the desktop's field and its inspector's cells (ibTextCtrl::GetButtonBitmap),
// a browser's (textEditor.js). Their own ids, though a glass is Find's and a cross is Delete's: what a field's button
// means is not those.
constexpr ibPictureID g_picDropDownButtonCLSID = picture_to_clsid("PC_DROPBTN");
constexpr ibPictureID g_picSelectButtonCLSID = picture_to_clsid("PC_SELBTN");
constexpr ibPictureID g_picOpenButtonCLSID = picture_to_clsid("PC_OPENBTN");
constexpr ibPictureID g_picClearButtonCLSID = picture_to_clsid("PC_CLRBTN");

#endif 
