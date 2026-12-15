// =============================================================================
// OES Enterprise — the name a form answers with (ThisForm.FormName).
//
// A form's module asks which form a value came from — in a choice handler, `Find(ChoiceSource.FormName, "Group")`,
// or a comparison with a full name. A form answers with the full name of the metaobject it was made from, the name
// its module carries in a call stack ("Catalog.Goods.Form.ItemForm"); a form made in code has none and answers "".
// The member is read only: a module that assigns it is refused by the member table, before the form is asked.
//
// DB-FREE AND UI-FREE: a fresh ibMetaDataApplicationFile that is never run, a form made in the test on a session with
// a frame (framedSession.h).
// =============================================================================

#include <gtest/gtest.h>

#include <wx/init.h>
#include <wx/log.h>                                  // wxLogStderr — a warning must not become a modal box

#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/appData.h"                         // the environment a form is made in

#include "frmserver/visualView/ctrl/form.h"
#include "framedSession.h"                           // KeyFrame, FramedSession — the frame a form is born against

#include <memory>

namespace {

struct FormName : ::testing::Test {
	wxInitializer m_wxInit;
	ibMetaDataApplicationFile cfg;

	// A form is born against its session's frame (framedSession.h).
	std::shared_ptr<FramedSession> session;
	std::unique_ptr<KeyFrame> frame;
	std::unique_ptr<ibSessionScope> scope;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());
		if (ibApplicationInstance::Get() == nullptr && !ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";

		session = std::make_shared<FramedSession>(wxT("form-name"), ibSessionKind::Workspace);
		frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
		session->Attach(frame.get());
		scope = std::make_unique<ibSessionScope>(session.get());
	}

	void TearDown() override {
		scope.reset();
		frame.reset();
		session.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// The member as a module reaches it: found by its name, then read.
	static ibString ReadFormName(ibValue& form) {
		const long prop = form.FindProp(ibT("FormName"));
		EXPECT_NE(prop, ibNOT_FOUND);
		ibValue name;
		EXPECT_TRUE(form.GetPropVal(prop, name));
		EXPECT_EQ(name.GetType(), TYPE_STRING);
		return name.GetString();
	}
};

} // namespace

// A form made in code has no metaobject: it answers an empty name, and the member is found all the same.
TEST_F(FormName, GetPropVal_FormMadeInCode_AnswersEmptyName)
{
	ibValue form(static_cast<ibValue*>(new ibValueForm()));
	EXPECT_TRUE(ReadFormName(form).IsEmpty());
}

// A form made from a catalog's form answers that form's full name — the one its module's call stack shows.
TEST_F(FormName, GetPropVal_FormMadeFromMetaObject_AnswersItsFullName)
{
	ibValueMetaObject* goods = cfg.CreateMetaObject(g_metaCatalogCLSID, cfg.GetRootMetaObject(), /*runObject*/ false);
	ASSERT_NE(goods, nullptr);
	goods->SetName(wxT("Goods"));
	auto* itemForm = dynamic_cast<ibValueMetaObjectFormBase*>(cfg.CreateMetaObject(g_metaFormCLSID, goods, false));
	ASSERT_NE(itemForm, nullptr);
	itemForm->SetName(wxT("ItemForm"));

	ibValue form(static_cast<ibValue*>(new ibValueForm(ibFormRequest(), itemForm, nullptr, nullptr)));
	const ibString name = ReadFormName(form);
	EXPECT_TRUE(name == wxT("Catalog.Goods.Form.ItemForm")) << name.ToStdString();
	EXPECT_TRUE(name == itemForm->GetFullName());
}

// The name is the metaobject's, not something a module may write: the member table refuses it as a target.
TEST_F(FormName, IsPropWritable_FormName_IsReadOnly)
{
	ibValue form(static_cast<ibValue*>(new ibValueForm()));
	const long prop = form.FindProp(ibT("FormName"));
	ASSERT_NE(prop, ibNOT_FOUND);
	EXPECT_TRUE(form.IsPropReadable(prop));
	EXPECT_FALSE(form.IsPropWritable(prop));
}
