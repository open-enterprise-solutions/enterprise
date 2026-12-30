// =============================================================================
// OES Enterprise — ibValueArray tests
//
// ibValueArray (backend/system/value/valueArray.h) is the script Array value:
// Add / Insert / Remove / Find / Contains / Sort / Sum over a vector<ibValue>.
// The LINQ pipeline and block-syntax orderby/distinct lean on it. Pure (no DB).
//
// RemoveByIndex is a regression guard: Remove(index) used to std::find the
// element whose VALUE equalled `index` (remove-by-value) instead of erasing the
// element AT that index — now fixed.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <vector>
#include "backend/system/value/valueArray.h"

TEST(ValueArray, EmptyByDefault) {
    ibValueArray a;
    EXPECT_TRUE(a.IsEmpty());
    EXPECT_EQ(a.Count(), 0u);
}

TEST(ValueArray, AddIncreasesCount) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(1)));
    a.Add(ibValue(ibString(wxT("x"))));
    EXPECT_FALSE(a.IsEmpty());
    EXPECT_EQ(a.Count(), 2u);
}

TEST(ValueArray, ContainsAndFind) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(10)));
    a.Add(ibValue(ibNumber(20)));
    EXPECT_TRUE(a.Contains(ibValue(ibNumber(20))));
    EXPECT_FALSE(a.Contains(ibValue(ibNumber(99))));
    EXPECT_EQ(a.Find(ibValue(ibNumber(20))).GetInteger(), 1);   // index 1
    EXPECT_TRUE(a.Find(ibValue(ibNumber(99))).IsEmpty());        // miss -> TYPE_EMPTY
}

TEST(ValueArray, InsertAtIndex) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(1)));
    a.Add(ibValue(ibNumber(3)));
    a.Insert(1, ibValue(ibNumber(2)));                           // [1, 2, 3]
    EXPECT_EQ(a.Count(), 3u);
    EXPECT_EQ(a.Find(ibValue(ibNumber(2))).GetInteger(), 1);
}

TEST(ValueArray, RemoveByIndex) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(10)));
    a.Add(ibValue(ibNumber(20)));
    a.Add(ibValue(ibNumber(30)));
    a.Remove(1);                                                 // element AT index 1 (value 20)
    EXPECT_EQ(a.Count(), 2u);
    EXPECT_TRUE (a.Contains(ibValue(ibNumber(10))));
    EXPECT_FALSE(a.Contains(ibValue(ibNumber(20))));            // the removed one
    EXPECT_TRUE (a.Contains(ibValue(ibNumber(30))));
}

TEST(ValueArray, ClearEmpties) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(1)));
    a.Clear();
    EXPECT_TRUE(a.IsEmpty());
}

TEST(ValueArray, SortAscending) {
    ibValueArray a;
    a.Add(ibValue(ibNumber(3)));
    a.Add(ibValue(ibNumber(1)));
    a.Add(ibValue(ibNumber(2)));
    a.Sort();
    EXPECT_EQ(a.Find(ibValue(ibNumber(1))).GetInteger(), 0);
    EXPECT_EQ(a.Find(ibValue(ibNumber(3))).GetInteger(), 2);
}

// Strings in the order a sort puts words (ibString::Cmp), whatever languages they are in - every
// alphabet in its own order, a capital beside its small letter: not the characters' numbers, which put "Banana" before
// "apple" and Yo (0401) before a (0430). Any other value keeps its own place, a number before a string.
TEST(ValueArray, SortPutsEveryAlphabetInItsOwnOrder) {
    const ibString apple(wxT("apple"));
    const ibString banana(wxT("Banana"));
    const ibString melon = ibString(ibT("\u0430\u0440\u0431\u0443\u0437"));                          // арбуз
    const ibString hedgehog = ibString(ibT("\u0401\u0436"));                                        // Ёж
    const ibString chinese = ibString(ibT("\u4E2D\u6587"));                                          // 中文
    ibValueArray a;
    for (const ibString& text : { chinese, hedgehog, banana, melon, apple })
        a.Add(ibValue(text));
    a.Add(ibValue(ibNumber(7)));

    a.Sort();
    EXPECT_EQ(a.Find(ibValue(ibNumber(7))).GetInteger(), 0);
    EXPECT_EQ(a.Find(ibValue(apple)).GetInteger(), 1);
    EXPECT_EQ(a.Find(ibValue(banana)).GetInteger(), 2);
    EXPECT_EQ(a.Find(ibValue(melon)).GetInteger(), 3);
    EXPECT_EQ(a.Find(ibValue(hedgehog)).GetInteger(), 4);
    EXPECT_EQ(a.Find(ibValue(chinese)).GetInteger(), 5);

    a.Sort(true);
    EXPECT_EQ(a.Find(ibValue(chinese)).GetInteger(), 0);
    EXPECT_EQ(a.Find(ibValue(apple)).GetInteger(), 4);
    EXPECT_EQ(a.Find(ibValue(ibNumber(7))).GetInteger(), 5);
}

TEST(ValueArray, ConstructFromVector) {
    std::vector<ibValue> v{ ibValue(ibNumber(5)), ibValue(ibNumber(6)) };
    ibValueArray a(v);
    EXPECT_EQ(a.Count(), 2u);
    EXPECT_TRUE(a.Contains(ibValue(ibNumber(6))));
}

TEST(ValueArray, SumNumeric) {
    const ibValuePtr<ibValueArray> a(new ibValueArray());   // counted: the sequence it is walked by holds it
    a->Add(ibValue(ibNumber(10)));
    a->Add(ibValue(ibNumber(20)));
    a->Add(ibValue(ibNumber(30)));
    ibValue sum;
    a->CallAsFunc(a->FindMethod(wxT("Sum")), sum, nullptr, 0);
    EXPECT_EQ(sum.GetInteger(), 60);

    // A cell that holds nothing is no term, wherever it stands (2026-12-30).
    a->Insert(0, ibValue());
    a->CallAsFunc(a->FindMethod(wxT("Sum")), sum, nullptr, 0);
    EXPECT_EQ(sum.GetInteger(), 60);
    a->CallAsFunc(a->FindMethod(wxT("Average")), sum, nullptr, 0);
    EXPECT_EQ(sum.GetInteger(), 20);
}

// Text is joined, as the script's '+' joins it. Sum kept only the first element (operator+ left a
// string as it was), so "1","2","3" answered "1".
TEST(ValueArray, SumOfText_JoinsIt) {
    const ibValuePtr<ibValueArray> a(new ibValueArray());   // counted: the sequence it is walked by holds it
    a->Add(ibValue(ibString(wxT("1"))));
    a->Add(ibValue(ibString(wxT("2"))));
    a->Add(ibValue(ibString(wxT("twelve"))));

    ibValue sum;
    a->CallAsFunc(a->FindMethod(wxT("Sum")), sum, nullptr, 0);
    EXPECT_EQ(sum.GetType(), ibValueTypes::TYPE_STRING);
    EXPECT_EQ(sum.GetString(), wxT("12twelve"));
}
