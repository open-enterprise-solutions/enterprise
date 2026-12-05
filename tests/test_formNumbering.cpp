// =============================================================================
// OES Enterprise - a form saved before one numbering, read again (issue #787).
//
// A form numbers its elements and its attributes with one counter now (ibValueForm::GenerateNewID), saved with it as
// NextId. A form saved before that numbered its attributes apart, from 1, and carries no NextId. Its constructor
// rebuilds the main attribute with the counter - as 2 - and the read used to keep that id, so the stored second
// attribute answered to 2 as well: a table bound to it was handed the main's object, and the designer fell.
//
// These pin, through the form's own save and load (WriteData / ReadData):
//
//   * the rebuilt main takes back the id it was stored under, and every attribute answers to its own id alone;
//   * the next id the form gives out is one nobody holds.
//
// DB-FREE AND UI-FREE: a form made in the test on a session with a frame (framedSession.h), as test_formFieldChoice.cpp.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/init.h>
#include <wx/log.h>                                  // wxLogStderr - a warning must not become a modal box

#include "backend/appData.h"                      // the environment a form is made in
#include "core/serialize/dataBuilder.h"
#include "protocol/protocol.h"                    // ibProtocol::ibForm::NextId

#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "framedSession.h"                           // KeyFrame, FramedSession - the frame a form is born against

#include <memory>
#include <vector>

namespace {

struct FormNumbering : ::testing::Test {
	wxInitializer m_wxInit;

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

		session = std::make_shared<FramedSession>(wxT("form-numbering"), ibSessionKind::Workspace);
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
};

// A form as its constructor leaves an object form: the main attribute already made, numbered by the counter.
ibValuePtr<ibValueForm> FormWithMain()
{
	ibValuePtr<ibValueForm> form(new ibValueForm());
	form->AddMainAttribute(wxT("Object"), g_valueStringCLSID, nullptr);
	return form;
}

// The form's node as a form saved before one numbering wrote it: its attributes numbered from 1 in their order, and no
// NextId.
void AsSavedBeforeOneNumbering(ibDataNode& node)
{
	node.RemoveField(ibProtocol::ibForm::NextId);
	ibDataNode& attributes = node.Child(ibProtocol::ibView::ibFormDesigner::Attributes);
	std::vector<ibDataNode> children;
	for (const ibDataNode& child : attributes.Children())
		children.push_back(child);
	attributes.RemoveChildren();
	std::int32_t id = 1;
	for (ibDataNode& child : children) {
		child.SetField(ibT("AttributeId"), ibDataValue::Int(id++));
		attributes.AddChild(child);
	}
}

} // namespace

TEST_F(FormNumbering, AFormSavedBeforeOneNumberingKeepsEachAttributesId)
{
	ibDataNode node;
	{
		ibValuePtr<ibValueForm> saved = FormWithMain();
		ASSERT_NE(saved->AddAttribute(wxT("Kinds"), g_valueStringCLSID, ibValue(ibString(wxT("a")))), nullptr);
		ASSERT_NE(saved->AddAttribute(wxT("Groups"), g_valueStringCLSID, ibValue(ibString(wxT("b")))), nullptr);
		ASSERT_TRUE(saved->WriteData(node));
	}
	AsSavedBeforeOneNumbering(node);

	ibValuePtr<ibValueForm> read = FormWithMain();
	ASSERT_EQ(read->GetMainAttribute()->GetId(), 2);   // the constructor's number, before the read
	ASSERT_TRUE(read->ReadData(node));

	ibFormAttributeValue* const main = read->GetMainAttribute();
	ASSERT_NE(main, nullptr);
	EXPECT_EQ(main->GetId(), 1);
	EXPECT_EQ(read->FindAttributeById(1), main);
	ASSERT_NE(read->FindAttributeById(2), nullptr);
	EXPECT_EQ(read->FindAttributeById(2)->GetName(), ibString(wxT("Kinds")));
	ASSERT_NE(read->FindAttributeById(3), nullptr);
	EXPECT_EQ(read->FindAttributeById(3)->GetName(), ibString(wxT("Groups")));

	// The counter starts under ids already given out - none was saved - and steps over them.
	const ibFormID next = read->GenerateNewID();
	EXPECT_EQ(read->FindAttributeById(next), nullptr);
	EXPECT_EQ(read->FindControlByID(next), nullptr);
}

// A form saved with one numbering reads as it was written: the main keeps the counter's id, nothing is renumbered.
TEST_F(FormNumbering, AFormSavedWithOneNumberingReadsAsWritten)
{
	ibDataNode node;
	ibMetaID kinds = 0;
	{
		ibValuePtr<ibValueForm> saved = FormWithMain();
		ibFormAttributeValue* const added = saved->AddAttribute(wxT("Kinds"), g_valueStringCLSID, ibValue(ibString(wxT("a"))));
		ASSERT_NE(added, nullptr);
		kinds = added->GetId();
		ASSERT_TRUE(saved->WriteData(node));
	}

	ibValuePtr<ibValueForm> read = FormWithMain();
	ASSERT_TRUE(read->ReadData(node));
	EXPECT_EQ(read->GetMainAttribute()->GetId(), 2);
	ASSERT_NE(read->FindAttributeById(kinds), nullptr);
	EXPECT_EQ(read->FindAttributeById(kinds)->GetName(), ibString(wxT("Kinds")));
	EXPECT_GT(read->GenerateNewID(), kinds);
}
