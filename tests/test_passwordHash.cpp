// =============================================================================
// OES Enterprise — password hashing tests
//
// Covers ibPasswordHash (core/crypto/passwordHash.h): PBKDF2-HMAC-SHA256
// storage format, verify (correct / wrong), per-hash salt, a bare MD5 refused,
// and the re-hash predicate (NeedsRehash).
//
// Security-critical surface that previously had no coverage. See the
// "Password Hashing" note in enterprise/CLAUDE.md and ibApplicationInstance::
// AuthenticateUser for the live re-hash flow.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include "core/crypto/passwordHash.h"
#include "core/utils/md5.hpp"

// ---------------------------------------------------------------------------
// Format + round-trip
// ---------------------------------------------------------------------------

TEST(PasswordHash, HashUsesPhcPbkdf2Format) {
    const ibString h = ibPasswordHash::Hash(wxT("correct horse"));
    EXPECT_TRUE(h.StartsWith(wxT("$pbkdf2-sha256$")));
    // PHC string is $pbkdf2-sha256$<iter>$<saltB64>$<hashB64> — four '$'.
    EXPECT_EQ(h.Freq(wxT('$')), 4);
}

TEST(PasswordHash, VerifyAcceptsCorrectPassword) {
    // Unicode round-trip: password built from explicit UTF-8 bytes (no raw
    // non-ASCII literal in source) = "s3cr3t-" + a Cyrillic word.
    const ibString pw = ibString::FromUTF8(
        "s3cr3t-\xD0\x9F\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C");
    const ibString h = ibPasswordHash::Hash(pw);
    EXPECT_TRUE(ibPasswordHash::Verify(pw, h));
}

TEST(PasswordHash, VerifyRejectsWrongPassword) {
    const ibString h = ibPasswordHash::Hash(wxT("s3cr3t"));
    EXPECT_FALSE(ibPasswordHash::Verify(wxT("s3cr3X"), h));
}

TEST(PasswordHash, VerifyRejectsEmptyAgainstNonEmpty) {
    const ibString h = ibPasswordHash::Hash(wxT("not-empty"));
    EXPECT_FALSE(ibPasswordHash::Verify(wxEmptyString, h));
}

TEST(PasswordHash, EmptyPasswordRoundTrips) {
    // An empty password that was actually hashed is a real PHC string.
    // That is a different value from a row whose hash column is blank.
    const ibString h = ibPasswordHash::Hash(wxEmptyString);
    EXPECT_FALSE(h.IsEmpty());
    EXPECT_TRUE(ibPasswordHash::Verify(wxEmptyString, h));
    EXPECT_FALSE(ibPasswordHash::Verify(wxT("x"), h));
}

TEST(PasswordHash, EmptyStoredHashMeansNoPassword) {
    EXPECT_TRUE(ibPasswordHash::Verify(wxEmptyString, wxEmptyString));
    EXPECT_FALSE(ibPasswordHash::Verify(wxT("x"), wxEmptyString));
}

TEST(PasswordToStore, Untouched_KeepsTheStoredHash) {
    const ibString stored = wxT("stored-hash");
    EXPECT_EQ(ibPasswordHash::PasswordToStore(stored, false, wxEmptyString), stored);
}

TEST(PasswordToStore, Cleared_StoresNoPassword) {
    EXPECT_TRUE(ibPasswordHash::PasswordToStore(wxT("stored-hash"), true, wxEmptyString).IsEmpty());
}

TEST(PasswordToStore, Typed_HashesTheText) {
    const ibString stored = ibPasswordHash::PasswordToStore(wxT("stored-hash"), true, wxT("secret"));
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("secret"), stored));
    EXPECT_FALSE(ibPasswordHash::Verify(wxT("stored-hash"), stored));
}

TEST(PasswordToStore, TypeAndDelete_StoresNoPassword) {
    // One character typed, then deleted: the box is empty, and so is the password.
    EXPECT_TRUE(ibPasswordHash::PasswordToStore(wxT("stored-hash"), true, wxEmptyString).IsEmpty());
}

TEST(PasswordToStore, AnyTypedText_IsAPassword) {
    // The text the box once showed in place of a hash is an ordinary password now.
    const ibString stored = ibPasswordHash::PasswordToStore(wxT("stored-hash"), true, wxT("12345678"));
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("12345678"), stored));
}

TEST(PasswordToStore, NewUserWithAnEmptyBox_StoresNoPassword) {
    EXPECT_TRUE(ibPasswordHash::PasswordToStore(wxEmptyString, false, wxEmptyString).IsEmpty());
}

// ---------------------------------------------------------------------------
// Known answers — a hash stored by any build is read by every other
// ---------------------------------------------------------------------------

TEST(PasswordHash, VerifiesKnownAnswers) {
    // RFC 7914, section 11: PBKDF2-HMAC-SHA256 with 64 bytes asked for, two blocks of output.
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("passwd"), wxT("$pbkdf2-sha256$1$c2FsdA==$")
        wxT("VawEblbjCJ/sFpHCJUS2BflBhSFt3gRl5oudV8INrLxJypzM8Xm2RZkWZLOdd+8xfHG4RbHjC9UJESBB06GXgw==")));
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("Password"), wxT("$pbkdf2-sha256$80000$TmFDbA==$")
        wxT("TdzY9guYviGDDO5e8icB+WQaRBjQTAQUrv8Ih2s0q1ah1CWhIlgzVJrbhBtRybMXaicr3ruh0HhHj2Kzl/M8jQ==")));
}

TEST(PasswordHash, VerifiesAPasswordLongerThanABlock) {
    // HMAC hashes a key longer than its 64-byte block first. The answer is Python's hashlib.pbkdf2_hmac.
    const ibString stored = wxT("$pbkdf2-sha256$1000$MDEyMzQ1Njc4OWFiY2RlZg==$YgGd7QqcAgyevSLKrC7Sm3fE1cM6SqcNTAOG/UD4xBQ=");
    EXPECT_TRUE(ibPasswordHash::Verify(ibString(ibT('k'), 100), stored));
    EXPECT_FALSE(ibPasswordHash::Verify(ibString(ibT('k'), 99), stored));
}

// ---------------------------------------------------------------------------
// Salt — same password hashes to different strings each time
// ---------------------------------------------------------------------------

TEST(PasswordHash, SaltMakesHashesUnique) {
    const ibString a = ibPasswordHash::Hash(wxT("same-password"));
    const ibString b = ibPasswordHash::Hash(wxT("same-password"));
    EXPECT_NE(a, b);                                   // random per-hash salt
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("same-password"), a));
    EXPECT_TRUE(ibPasswordHash::Verify(wxT("same-password"), b));
}

// ---------------------------------------------------------------------------
// A bare MD5 is no stored form
// ---------------------------------------------------------------------------

TEST(PasswordHash, ABareMd5IsNoPassword) {
    // The only stored form is PBKDF2: 32 hex digits of an MD5 log nobody in, and are not
    // taken for something to re-hash either.
    const ibString md5 = ibMD5::ComputeMd5(wxT("oldpass"));
    ASSERT_EQ(md5.length(), 32u);
    EXPECT_FALSE(ibPasswordHash::Verify(wxT("oldpass"), md5));
    EXPECT_FALSE(ibPasswordHash::NeedsRehash(md5));
}

// ---------------------------------------------------------------------------
// Re-hash predicate
// ---------------------------------------------------------------------------

TEST(PasswordHash, NeedsRehashFalseForFreshHash) {
    const ibString modern = ibPasswordHash::Hash(wxT("x"));
    EXPECT_FALSE(ibPasswordHash::NeedsRehash(modern));
}
