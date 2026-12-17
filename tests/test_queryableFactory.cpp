// =============================================================================
// OES Enterprise — the query's source factory: a name is a view, and a rename moves it
//
// A query names its sources (`AccountingRegister.Ledger.Turnovers`), and the factory finds the descriptor by that
// name. The descriptor COMPUTES its name from its metaobject, so a rename moves it — and the factory, which files
// by name, files it again at the rename (RebuildNames) — not at the next lookup, as the ctor registry does
// (test_ctorRegistry.cpp): it is looked up from every query's thread, and a lookup must only read.
//
// Measured on 2026-12-17: `Ledger` renamed `ContinentalLedger` was refused by every query under its new name; an
// object then created as `Ledger` and deleted took the old entry with it, and the register was refused under both.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/query/queryableFactory.h"

namespace {

// A stand-in for a metaobject's descriptor: the factory asks it for its namespace and its name, and for a queryable
// only to index it by table — none here, so it is filed by name alone. The name is MUTABLE for the same reason it is
// computed in the real thing — the metaobject behind it gets renamed.
class ibFakeSourceDescriptor : public ibQueryableSourceDescriptor {
public:
	ibFakeSourceDescriptor(const ibString& ns, const ibString& name) : m_ns(ns), m_name(name) {}

	virtual ibString GetNamespace() const override { return m_ns; }
	virtual ibString GetName() const override { return m_name; }
	virtual std::shared_ptr<const ibBackendQueryable> CreateQueryable(ibValue**, long,
		const std::vector<ibQueryPredicatePtr>&, const ibQueryReadColumns&) override { return nullptr; }

	void Rename(const ibString& name) { m_name = name; }

private:
	ibString m_ns;
	ibString m_name;
};

// The per-application factory's road in: the default constructor is the subclass's.
class ibTestQueryableFactory : public ibQueryableFactory {
public:
	ibTestQueryableFactory() = default;
};

} // namespace

TEST(QueryableFactory, RenameIsFoundUnderTheNewName) {
	ibTestQueryableFactory factory;
	ibFakeSourceDescriptor ledger(ibT("AccountingRegister"), ibT("Ledger"));
	factory.Register(&ledger);

	ledger.Rename(ibT("ContinentalLedger"));
	factory.RebuildNames();

	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("ContinentalLedger")), &ledger);
	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("Ledger")), nullptr);
	EXPECT_TRUE(factory.HasNamespace(ibT("AccountingRegister")));
}

TEST(QueryableFactory, UnregisterAfterRenameLeavesNoStaleName) {
	ibTestQueryableFactory factory;
	ibFakeSourceDescriptor ledger(ibT("AccountingRegister"), ibT("Ledger"));
	factory.Register(&ledger);

	ledger.Rename(ibT("ContinentalLedger"));
	factory.RebuildNames();
	factory.Unregister(&ledger);

	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("Ledger")), nullptr);
	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("ContinentalLedger")), nullptr);
	EXPECT_FALSE(factory.HasNamespace(ibT("AccountingRegister")));
}

// The day's case whole: renamed, a new object takes the freed name, and is deleted — the renamed one is still found.
TEST(QueryableFactory, ANewObjectUnderTheFreedNameDoesNotTakeTheRenamedOne) {
	ibTestQueryableFactory factory;
	ibFakeSourceDescriptor ledger(ibT("AccountingRegister"), ibT("Ledger"));
	factory.Register(&ledger);
	ledger.Rename(ibT("ContinentalLedger"));
	factory.RebuildNames();

	{
		ibFakeSourceDescriptor fresh(ibT("AccountingRegister"), ibT("Ledger"));
		factory.Register(&fresh);
		EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("Ledger")), &fresh);
		factory.Unregister(&fresh);
	}

	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("Ledger")), nullptr);
	EXPECT_EQ(factory.FindDescriptor(ibT("AccountingRegister"), ibT("ContinentalLedger")), &ledger);
}

// A moved entry does not push out one that stands under its new name: the later registration wins, as Register rules.
TEST(QueryableFactory, RebuildKeepsTheEntryThatDidNotMove) {
	ibTestQueryableFactory factory;
	ibFakeSourceDescriptor first(ibT("Catalog"), ibT("Goods"));
	ibFakeSourceDescriptor second(ibT("Catalog"), ibT("Items"));
	factory.Register(&first);
	factory.Register(&second);

	first.Rename(ibT("Items"));
	factory.RebuildNames();

	EXPECT_EQ(factory.FindDescriptor(ibT("Catalog"), ibT("Items")), &second);
	EXPECT_EQ(factory.FindDescriptor(ibT("Catalog"), ibT("Goods")), nullptr);
}
