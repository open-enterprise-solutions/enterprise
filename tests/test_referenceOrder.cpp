// =============================================================================
// The order of references in memory (ibValueReferenceDataObject::CompareValueLS): by the kind first - catalogs on
// top, the other kinds a reference names (the charts) after them, documents in the middle, enumerations at the
// bottom - then by the family and the metaobject. Against an application made in memory: nothing is read, so the
// references stay raw, and the kind alone orders them.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT - the engine's headers include no wx

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"   // g_metaCatalogCLSID and the other kinds
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/system/value/valueArray.h"

#include <wx/init.h>

TEST(ReferenceOrder, CatalogsComeFirstThenTheChartsThenDocumentsAndEnumerationsLast)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	std::shared_ptr<ibMetaDataApplicationFile> cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
	ActiveMetaDataAccess::Replace(cfg);
	struct Release {
		const short codeStyle = ibCompileCode::GetCodeStyle();
		~Release()
		{
			ibCompileCode::SetCodeStyle(codeStyle);
			ibApplicationInstance::DestroyAppDataEnv();
		}
	} release;

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	// Made in the order the kinds do NOT go in, so the order of their metaIds cannot pass for the kinds'.
	ibValueMetaObject* rates = cfg->CreateMetaObject(g_metaEnumerationCLSID, root, false);
	ibValueMetaObject* sale = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
	ibValueMetaObject* accounts = cfg->CreateMetaObject(g_metaChartOfAccountsCLSID, root, false);
	ibValueMetaObject* goods = cfg->CreateMetaObject(g_metaCatalogCLSID, root, false);
	ASSERT_NE(rates, nullptr);
	ASSERT_NE(sale, nullptr);
	ASSERT_NE(accounts, nullptr);
	ASSERT_NE(goods, nullptr);
	rates->SetName(wxT("VatRates"));
	sale->SetName(wxT("Sale"));
	accounts->SetName(wxT("Accounts"));
	goods->SetName(wxT("Goods"));
	ASSERT_TRUE(cfg->RunDatabase());

	const auto referenceTo = [&](const ibValueMetaObject* metaObject) {
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), metaObject->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
	};
	const ibValue rate = referenceTo(rates), document = referenceTo(sale), account = referenceTo(accounts),
		item = referenceTo(goods);

	ibValueArray list;
	for (const ibValue& reference : { rate, document, account, item })
		list.Add(reference);
	list.Sort();
	EXPECT_EQ(list.Find(item).GetInteger(), 0);
	EXPECT_EQ(list.Find(account).GetInteger(), 1);
	EXPECT_EQ(list.Find(document).GetInteger(), 2);
	EXPECT_EQ(list.Find(rate).GetInteger(), 3);

	// …and two of one kind are never the same reference, whatever is in hand of them.
	const ibValue another = referenceTo(goods);
	EXPECT_NE(item.CompareValueLS(another), 0);
	EXPECT_EQ(item.CompareValueLS(another), -another.CompareValueLS(item));
}
