////////////////////////////////////////////////////////////////////////////
//	Description : ibDataNode / ibBinaryProvider round-trip + named-field tests.
//	              Pure structure layer — no DB, no metadata bring-up.
////////////////////////////////////////////////////////////////////////////

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <cstring>
#include <vector>

#include "core/serialize/dataBuilder.h"

namespace {

ibMemoryBuffer Blob(const char* s) {
	return ibMemoryBuffer(s, strlen(s));
}

// Root with a data blob + two same-clsid sibling children, one of which has a
// grandchild. Blobs stand in for the per-node SaveMeta payload (stage 1).
ibDataNode MakeTree() {
	ibDataNode root(1001, 1);
	root.AddField(ibT("name"), ibDataValue::String(wxT("RootName")));
	root.AddField(ibT("id"), ibDataValue::Int(99));
	root.AddField(ibT("flag"), ibDataValue::Bool(true));
	root.SetRawData(Blob("ROOT-DATA"));
	// Both children first, then the first one, read out, filled where it lies (Handle) — a child read out is its bytes,
	// and a write to it alone would make a node of its own.
	root.AddChild(2002, 2).SetRawData(Blob("child-A"));
	root.AddChild(2002, 3).SetRawData(Blob("child-B"));
	root.Handle(root.Children()[0]).AddChild(3003, 4).SetRawData(Blob("grandchild"));
	return root;
}

ibMemoryBuffer WriteFull(const ibDataNode& root) {
	// Frame the root with its clsid/metaId identity (what the application container adds),
	// then the provider writes the INNER content — symmetric with ReadFull, which peels
	// the same two frames before handing the inner to Read. (Provider.Write is content
	// only: "Root CONTENT only — symmetric with Read".)
	ibWriterMemory inner;
	ibBinaryProvider().Write(root, inner);
	ibWriterMemory meta;
	meta.w_chunk((std::uint64_t)root.GetMetaId(), inner.pointer(), inner.size());
	ibWriterMemory w;
	w.w_chunk((std::uint64_t)root.GetClsid(), meta.pointer(), meta.size());
	return w.buffer();
}

// Peel the root's clsid + metaId framing (as the application container does), then
// hand the INNER content to provider.Read.
ibDataNode ReadFull(const ibMemoryBuffer& buf, ibClassId& clsidOut, ibMetaId& metaOut) {
	ibReaderMemory reader(buf);
	std::uint64_t clsid = 0;
	ibReaderMemory* clsidChunk = reader.open_chunk_iterator(clsid);
	EXPECT_TRUE(clsidChunk != nullptr);
	std::uint64_t metaId = 0;
	ibReaderMemory* metaChunk = clsidChunk->open_chunk_iterator(metaId);
	EXPECT_TRUE(metaChunk != nullptr);
	clsidOut = (ibClassId)clsid;
	metaOut = (ibMetaId)metaId;
	ibDataNode node((ibClassId)clsid, (ibMetaId)metaId);
	ibBinaryProvider().Read(*metaChunk, node);
	metaChunk->close();
	clsidChunk->close();
	return node;
}

} // namespace

// The linchpin: write -> read -> write must be byte-for-byte identical.
TEST(DataNode, BinaryProvider_RoundTrip_ByteIdentical) {
	ibDataNode tree = MakeTree();
	ibMemoryBuffer buf1 = WriteFull(tree);

	ibClassId clsid = 0;
	ibMetaId metaId = 0;
	ibDataNode tree2 = ReadFull(buf1, clsid, metaId);
	EXPECT_EQ(clsid, (ibClassId)1001);
	EXPECT_EQ(metaId, (ibMetaId)1);

	ibMemoryBuffer buf2 = WriteFull(tree2);

	ASSERT_EQ(buf1.GetDataLen(), buf2.GetDataLen());
	EXPECT_EQ(0, memcmp(buf1.GetData(), buf2.GetData(), buf1.GetDataLen()));
}

TEST(DataNode, BinaryProvider_RoundTrip_StructurePreserved) {
	ibDataNode tree = MakeTree();
	ibMemoryBuffer buf1 = WriteFull(tree);
	ibClassId clsid = 0;
	ibMetaId metaId = 0;
	ibDataNode t2 = ReadFull(buf1, clsid, metaId);

	ASSERT_EQ(t2.Children().size(), (size_t)2);
	EXPECT_EQ(t2.Children()[0].GetClsid(), (ibClassId)2002);
	EXPECT_EQ(t2.Children()[0].GetMetaId(), (ibMetaId)2);
	ASSERT_EQ(t2.Children()[0].Children().size(), (size_t)1);
	EXPECT_EQ(t2.Children()[0].Children()[0].GetClsid(), (ibClassId)3003);

	const ibMemoryBuffer& rd = t2.Children()[1].RawData();
	ASSERT_EQ(rd.GetDataLen(), strlen("child-B"));
	EXPECT_EQ(0, memcmp(rd.GetData(), "child-B", rd.GetDataLen()));

	// named fields survive the binary provider round-trip
	auto fName = t2.FindField(ibT("name"));
	ASSERT_TRUE(fName);
	EXPECT_EQ(fName->AsString(), wxT("RootName"));
	auto fId = t2.FindField(ibT("id"));
	ASSERT_TRUE(fId);
	EXPECT_EQ(fId->AsInt(), (std::int64_t)99);
	auto fFlag = t2.FindField(ibT("flag"));
	ASSERT_TRUE(fFlag);
	EXPECT_TRUE(fFlag->AsBool());
}

// ⭐ A NEW NODE KEEPS THE IDENTITY IT IS GIVEN — a builder's root (ibDataBuilder::Root) has no bytes until its first
// write, and BuildDataNode's first is SetClsid: the clsid went over the node's counts, the root framed itself as
// chunk(0), and a new base refused its own application as "another format".
TEST(DataNode, ANewNodeKeepsTheIdentityItIsGiven) {
	ibDataNode root;
	root.SetClsid(1001);
	root.SetMetaId(1);
	root.AddField(ibT("name"), ibDataValue::String(wxT("RootName")));
	root.AddChild(2002, 2);
	EXPECT_EQ(root.GetClsid(), (ibClassId)1001);
	EXPECT_EQ(root.GetMetaId(), (ibMetaId)1);

	ibClassId clsid = 0;
	ibMetaId metaId = 0;
	const ibDataNode read = ReadFull(WriteFull(root), clsid, metaId);
	EXPECT_EQ(clsid, (ibClassId)1001);
	EXPECT_EQ(metaId, (ibMetaId)1);
	ASSERT_EQ(read.Children().size(), (size_t)1);
	ASSERT_TRUE(read.Has(ibT("name")));
	EXPECT_EQ(read.FindField(ibT("name"))->AsString(), wxT("RootName"));
}

// Typed values: SetValue<T> writes, GetValue<T> reads back (round-trip).
TEST(DataNode, NamedFields_TypedValues_RoundTrip) {
	ibDataNode n;
	n.SetValue(ibT("name"), ibString(wxT("Catalog1")));
	n.SetValue(ibT("flag"), true);
	n.SetValue(ibT("num"), (std::int32_t)-42);

	EXPECT_EQ(n.GetValue<ibString>(ibT("name")), wxT("Catalog1"));
	EXPECT_TRUE(n.GetValue<bool>(ibT("flag")));
	EXPECT_EQ(n.GetValue<std::int32_t>(ibT("num")), -42);
}

// ⭐ A DATE IS STORED AS ITSELF (format 3): an ibDateTime's count, read back as the same date, the empty
// date as the empty date - by the scalar and through the typed codec alike.
TEST(DataNode, ADateIsStoredAsItself) {
	ibDataNode written(1001, 7);
	written.AddField(ibT("is_empty"), ibDataValue::Date(ibDateTime()));
	written.AddField(ibT("a_date"),   ibDataValue::Date(ibDateTime(2026, 3, 29, 2, 30)));

	ibClassId clsid = 0; ibMetaId metaId = 0;
	const ibDataNode read = ReadFull(WriteFull(written), clsid, metaId);
	ASSERT_TRUE(read.Has(ibT("is_empty")));
	EXPECT_TRUE(read.FindField(ibT("is_empty"))->AsDate().IsEmpty());
	EXPECT_EQ(ibDateTime(2026, 3, 29, 2, 30), read.FindField(ibT("a_date"))->AsDate());

	EXPECT_EQ(ibDateTime(2026, 3, 29, 2, 30), read.GetValue<ibDateTime>(ibT("a_date")));
	EXPECT_TRUE(read.GetValue<ibDateTime>(ibT("is_empty")).IsEmpty());
	ibDataNode again;
	again.SetValue(ibT("d"), ibDateTime(2025, 1, 15, 10, 30));
	again.SetValue(ibT("none"), ibDateTime());
	EXPECT_EQ(ibDateTime(2025, 1, 15, 10, 30), again.FindField(ibT("d"))->AsDate());
	EXPECT_TRUE(again.FindField(ibT("none"))->AsDate().IsEmpty());
}

// ⭐ A GUID IS STORED AS ITS 16 BYTES (format 9), not its 36 characters: the same field with nothing in it is 16 bytes
// shorter. Read from its text too, where a text form carried it as a string (the JSON view).
TEST(DataNode, AGuidIsStoredAsItsSixteenBytes) {
	const ibGuid key(ibString(wxT("0f8fad5b-d9cb-469f-a165-70867728950e")));
	ibDataNode written(1001, 7);
	written.AddField(ibT("key"), ibDataValue::Guid(key));
	ibDataNode none(1001, 7);
	none.AddField(ibT("key"), ibDataValue());
	EXPECT_EQ(WriteFull(written).GetDataLen() - WriteFull(none).GetDataLen(), 16u);

	ibClassId clsid = 0; ibMetaId metaId = 0;
	const ibDataNode read = ReadFull(WriteFull(written), clsid, metaId);
	ASSERT_TRUE(read.Has(ibT("key")));
	EXPECT_EQ(read.FindField(ibT("key"))->Kind(), ibDataKind::Guid);
	EXPECT_EQ(read.FindField(ibT("key"))->AsGuid(), key);
	EXPECT_EQ(ibDataValue::String(key.str()).AsGuid(), key);
	EXPECT_EQ(ibDataValue::String(ibString()).AsGuid(), ibGuid());   // "" is the nil guid, as AsDate's empty date
	EXPECT_ANY_THROW(ibDataValue::String(ibString(wxT("not-a-guid"))).AsGuid());
	// …and read as a string, it is its text: a reader that took the guid's text before reads it still.
	EXPECT_EQ(read.GetValue<ibString>(ibT("key")), key.str());
	EXPECT_EQ(read.GetValue<ibGuid>(ibT("key")), key);
}

// ⭐ THE PACKET IS VERSION 3, and that is the one read: a packet of any other version is refused, naming both.
TEST(DataNode, APacketOfAnotherVersionIsRefused) {
	ibDataNode root(1001, 7);
	root.AddField(ibT("name"), ibDataValue::String(wxT("Goods")));
	ibMemoryBuffer packet;
	ASSERT_TRUE(ibBinaryProvider().Write(root, packet));
	ASSERT_GE(packet.GetDataLen(), 6u);
	const unsigned char* const written = static_cast<const unsigned char*>(packet.GetData());
	EXPECT_EQ(written[4] | written[5] << 8, 3);

	ibDataNode read;
	ASSERT_TRUE(ibBinaryProvider().Read(packet, read));
	EXPECT_EQ(read.GetValue<ibString>(ibT("name")), wxT("Goods"));

	ibMemoryBuffer older(packet.GetData(), packet.GetDataLen());   // a copy of its own, to write the version into
	static_cast<unsigned char*>(older.GetData())[4] = 2;
	EXPECT_ANY_THROW(ibBinaryProvider().Read(older, read));

	ibMemoryBuffer newer(packet.GetData(), packet.GetDataLen());
	static_cast<unsigned char*>(newer.GetData())[4] = 4;
	EXPECT_ANY_THROW(ibBinaryProvider().Read(newer, read));
}

// ⭐ THE FLAGS AND THE WORD AFTER THE LENGTH ARE WRITTEN 0 AND READ AS 0: free for what a later version says there, so a
// packet that sets them is refused rather than read as if they said nothing.
TEST(DataNode, Read_PacketWithFlagsOrTheFreeWordSet_IsRefused) {
	ibDataNode root(1001, 7);
	root.AddField(ibT("name"), ibDataValue::String(wxT("Goods")));
	ibMemoryBuffer packet;
	ASSERT_TRUE(ibBinaryProvider().Write(root, packet));
	const unsigned char* const written = static_cast<const unsigned char*>(packet.GetData());
	for (int at = 6; at < 8; at++)
		EXPECT_EQ(written[at], 0) << "the flags are written 0";
	for (int at = 12; at < 16; at++)
		EXPECT_EQ(written[at], 0) << "the word after the length is written 0";

	ibDataNode read;
	ibMemoryBuffer flagged(packet.GetData(), packet.GetDataLen());
	static_cast<unsigned char*>(flagged.GetData())[6] = 1;
	EXPECT_ANY_THROW(ibBinaryProvider().Read(flagged, read));

	ibMemoryBuffer worded(packet.GetData(), packet.GetDataLen());
	static_cast<unsigned char*>(worded.GetData())[12] = 1;
	EXPECT_ANY_THROW(ibBinaryProvider().Read(worded, read));
}

// ⭐ A NODE'S ID IS 64 BITS (version 3): a row of a package's object is named by its application's metaId — the package
// in its upper bits — and comes back whole through the packet (through the text: test_jsonProvider.cpp).
TEST(DataNode, ANodesId_PastThirtyTwoBits_ComesBackWhole) {
	const std::int64_t id = (std::int64_t(4096) << 20) | 1005;
	ibDataNode root(1001, id);
	ibDataNode& row = root.AddChild(0, id + 1);
	row.SetValue(ibT("Title"), ibString(wxT("Contracts")));

	ibMemoryBuffer packet;
	ASSERT_TRUE(ibBinaryProvider().Write(root, packet));
	ibDataNode read;
	ASSERT_TRUE(ibBinaryProvider().Read(packet, read));
	EXPECT_EQ(read.GetMetaId(), id);
	ASSERT_EQ(read.Children().size(), 1u);
	EXPECT_EQ(read.Children()[0].GetMetaId(), id + 1);
	EXPECT_EQ(read.GetClsid(), (ibClassId)1001);

	ibDataNode set;
	set.SetMetaId(id);
	EXPECT_EQ(set.GetMetaId(), id);
}

// ⭐ A NODE READ OUT, WALKED CHILD BY CHILD AS HANDLES: the first handle makes it a root of its own, and the rest of the
// walk — read out before — is still found where it lies. A form's layout read out of its blob was walked so, and the
// second child's handle read past the bytes (2026-12-11).
TEST(DataNode, AWalkOverANodeReadOut_TakesEveryChildAsAHandle) {
	ibDataNode outer(1001, 1);
	ibDataNode& inner = outer.Child(ibT("Form"));
	inner.SetValue(ibT("Name"), ibString(wxT("Form")));
	for (std::int64_t id = 2; id <= 4; ++id)
		inner.AddChild(2002, id).AddChild(3003, id * 10);
	ibDataNode form = *outer.FindChild(ibT("Form"));

	std::vector<ibDataNode*> grandchildren;
	for (const ibDataNode& child : form.Children()) {
		ibDataNode& handle = form.Handle(child);
		EXPECT_EQ(handle.GetMetaId(), child.GetMetaId());
		for (const ibDataNode& grandchild : handle.Children()) {
			ibDataNode& deeper = handle.Handle(grandchild);
			EXPECT_EQ(deeper.GetMetaId(), child.GetMetaId() * 10);
			grandchildren.push_back(&deeper);
		}
	}
	ASSERT_EQ(grandchildren.size(), 3u);

	// …and filled where it lies: in the node read out, not in the one it was read out of.
	grandchildren.back()->SetField(ibT("Visible"), ibDataValue::Bool(false));
	EXPECT_TRUE(form.Children()[2].Children()[0].Has(ibT("Visible")));
	EXPECT_EQ(form.Children()[2].Children()[0].GetMetaId(), 40);
	EXPECT_FALSE(outer.FindChild(ibT("Form"))->Children()[2].Children()[0].Has(ibT("Visible")));
}

// Optimistic cursor: out-of-order access still resolves; absent name defaults.
TEST(DataNode, NamedFields_OptimisticCursor_ReorderedAndMissing) {
	ibDataNode n;
	n.SetValue(ibT("a"), ibString(wxT("A")));
	n.SetValue(ibT("b"), ibString(wxT("B")));
	n.SetValue(ibT("c"), ibString(wxT("C")));

	EXPECT_EQ(n.GetValue<ibString>(ibT("c")), wxT("C"));
	EXPECT_EQ(n.GetValue<ibString>(ibT("a")), wxT("A"));
	EXPECT_EQ(n.GetValue<ibString>(ibT("b")), wxT("B"));
	// absent name -> default-constructed (empty)
	EXPECT_TRUE(n.GetValue<ibString>(ibT("zzz")).IsEmpty());
}

// A list shorter than it is read is a file put together by hand: what is not there is empty, as an absent field is.
TEST(DataNode, PastTheEndOfAList_ThereIsNone) {
	const ibDataValue list = ibDataValue::Array({ ibDataValue::Int(7) });
	EXPECT_EQ(list.AsArray()[0].AsInt(), 7);
	EXPECT_EQ(list.AsArray()[1].Kind(), ibDataKind::Empty);
	EXPECT_EQ(ibDataValue::Array({}).AsArray()[3].Kind(), ibDataKind::Empty);
}
