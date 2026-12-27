////////////////////////////////////////////////////////////////////////////
//	Description : a picture is a PNG's bytes, a photo's or an SVG's text, told apart by the bytes themselves
////////////////////////////////////////////////////////////////////////////
//
// ibPicture (core/graphics/picture.h): an engine's picture is kept and sent as its drawing, an image a person gave as
// its PNG. Its size, its scaling and its SVG answer for both, each as the bytes are.

#include <cstring>   // std::memcmp - two PNGs byte for byte
#include <string>

#include <gtest/gtest.h>

#include "core/graphics/picture.h"
#include "core/utils/base64.h"   // ibBase64 - the photo the tests read

namespace {

// 16 by 12, a blue plate - wider than it is high, so a size read the wrong way round shows
const ibString kPlate = ibT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='12' viewBox='0 0 16 12'>"
	"<rect x='2' y='2' width='12' height='8' fill='#1c6fd1'/></svg>");

}

TEST(Picture, ADrawing_IsKeptAsItsText)
{
	const ibPicture drawing = ibPicture::FromSvg(kPlate);
	ASSERT_TRUE(drawing.IsOk());
	EXPECT_TRUE(drawing.ToSvg(0) == kPlate) << "said as SVG, a drawing is itself - no pixels traced";
}

TEST(Picture, ADrawing_IsAsBigAsItsTextSays)
{
	EXPECT_TRUE(ibPicture::FromSvg(kPlate).GetSize() == ibSize(16, 12));
}

TEST(Picture, ADrawingScaled_IsItsPngDrawnAtThatSize)
{
	const ibPicture drawn = ibPicture::FromSvg(kPlate).Scale(ibSize(32, 24));
	ASSERT_TRUE(drawn.IsOk());
	EXPECT_TRUE(drawn.GetSize() == ibSize(32, 24));
	const ibPicture made = ibPicture::FromSvg(kPlate, ibSize(32, 24));
	ASSERT_EQ(drawn.GetData().GetDataLen(), made.GetData().GetDataLen());
	EXPECT_EQ(std::memcmp(drawn.GetData().GetData(), made.GetData().GetData(), made.GetData().GetDataLen()), 0);
}

// …its sides the size's, as a PNG's: what a sheet's picture stretched over its box is drawn by. Fitted into the corner, as
// FromSvg fits it, the right half of a wider box stood empty (2026-12-26, bars no scanner read).
TEST(Picture, ADrawingScaled_FillsTheSizeAsked)
{
	const ibString ground = ibT("<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10' viewBox='0 0 10 10'><rect width='10' height='10' fill='#1c6fd1'/></svg>");
	EXPECT_TRUE(ibPicture::FromSvg(ground).Scale(ibSize(40, 10)).ToSvg(1).IsEmpty() == false) << "one rectangle over the whole of it";
	EXPECT_NE(ibPicture::FromSvg(ground).Scale(ibSize(40, 10)).ToSvg(1).Find(ibT("40")), ibNOT_FOUND);
	EXPECT_TRUE(ibPicture::FromSvg(ground, ibSize(40, 10)).GetSize() == ibSize(40, 10)) << "…fitted, it is that size too, and empty past its own";
}

// For paper, a drawing is drawn finer than a screen shows it; a PNG is not made of more pixels than twice.
TEST(Picture, ForPrint_ADrawingIsFourTimesFiner)
{
	EXPECT_TRUE(ibPicture::FromSvg(kPlate).ScaleForPrint(ibSize(16, 12)).GetSize() == ibSize(64, 48));
	const ibPicture png = ibPicture::FromSvg(kPlate, ibSize(16, 12));
	EXPECT_TRUE(png.ScaleForPrint(ibSize(16, 12)).GetSize() == ibSize(32, 24));
	EXPECT_TRUE(png.ScaleForPrint(ibSize(8, 6)).GetSize() == ibSize(16, 12)) << "its own pixels are enough";
}

TEST(Picture, APng_StaysAPng)
{
	const ibPicture png = ibPicture::FromSvg(kPlate, ibSize(16, 12));
	const ibPicture read(png.GetData());
	EXPECT_TRUE(read.GetSize() == ibSize(16, 12));
	// itself at its own size, the same bytes
	EXPECT_EQ(read.Scale(ibSize(16, 12)).GetData().GetData(), png.GetData().GetData());
	EXPECT_TRUE(read.Scale(ibSize(8, 6)).GetSize() == ibSize(8, 6));
	EXPECT_FALSE(read.ToSvg(4096).IsEmpty()) << "a PNG's pixels said as SVG";
}

TEST(Picture, BytesThatAreNeither_AreNoPicture)
{
	const char bytes[] = "not a picture";
	const ibPicture neither(ibMemoryBuffer(bytes, sizeof(bytes) - 1));
	EXPECT_TRUE(neither.GetSize() == ibSize());
	EXPECT_FALSE(neither.Scale(ibSize(16, 16)).IsOk());
	EXPECT_TRUE(neither.ToSvg(4096).IsEmpty());
}

// A drawing that draws nothing - here a shape with neither fill nor stroke - is no picture, not a transparent square
// taken as set.
TEST(Picture, ADrawingOfNothing_ScalesToNone)
{
	const ibPicture nothing = ibPicture::FromSvg(ibT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
		"<rect x='2' y='2' width='12' height='12' fill='none'/></svg>"));
	EXPECT_FALSE(nothing.Scale(ibSize(16, 16)).IsOk());
}

// ---- a photo: a JPEG 16 by 8, its left half red and its right half blue, as a phone or a camera hands one over ----

namespace {

std::string BytesOf(const char* base64)
{
	ibMemoryBuffer bytes;
	ibBase64::Read(ibString::FromUTF8(base64), bytes);
	return std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
}

const std::string kPhoto = BytesOf(
	"/9j/4AAQSkZJRgABAQEAYABgAAD/2wBDAAQCAwMDAgQDAwMEBAQEBQkGBQUFBQsICAYJDQsNDQ0LDAwOEBQRDg8TDwwMEhgSExUWFxcXDhEZGxkWGhQWFxb/"
	"2wBDAQQEBAUFBQoGBgoWDwwPFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhb/wAARCAAIABADASIAAhEBAxEB/8QA"
	"HwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkK"
	"FhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXG"
	"x8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAEC"
	"AxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOE"
	"hYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDxevIaKK/V"
	"Poy/8zb/ALgf+5j9q+kN/wAyz/uN/wC4j//Z");

// …and what a PNG begins with.
const char kPng[] = { char(0x89), 'P', 'N', 'G' };

ibPicture PictureOf(const std::string& bytes) { return ibPicture(ibMemoryBuffer(bytes.data(), bytes.size())); }

// The photo as a phone writes it that was held another way: an Exif segment of one entry, the Orientation, after its first two bytes.
std::string TurnedPhoto(char orientation)
{
	const std::string tiff = std::string("II*\0\x08\0\0\0", 8) + std::string("\x01\0", 2)
		+ std::string("\x12\x01\x03\0\x01\0\0\0", 8) + std::string(1, orientation) + std::string(3, '\0') + std::string(4, '\0');
	const std::string body = std::string("Exif\0\0", 6) + tiff;
	const size_t length = body.size() + 2;
	return kPhoto.substr(0, 2) + char(0xFF) + char(0xE1) + char(length >> 8) + char(length & 0xFF) + body + kPhoto.substr(2);
}

// The first path of the picture's drawing at one pixel a colour: what stands in its top left corner.
bool IsRedFirst(const ibPicture& picture, const ibSize& size)
{
	const ibString svg = picture.Scale(size).ToSvg(8);
	const int red = svg.Find(ibT("#f")), blue = svg.Find(ibT("#0"));
	return red != ibNOT_FOUND && (blue == ibNOT_FOUND || red < blue);
}

}

TEST(Picture, APhoto_IsReadAndScaledToAPng)
{
	const ibPicture photo = PictureOf(kPhoto);
	EXPECT_TRUE(ibPicture::CanRead(photo.GetData()));
	EXPECT_FALSE(ibPicture::CanRead(ibMemoryBuffer("a letter", 8)));
	EXPECT_TRUE(photo.GetSize() == ibSize(16, 8));
	const ibPicture small = photo.Scale(ibSize(2, 1));
	ASSERT_TRUE(small.IsOk());
	EXPECT_TRUE(small.GetSize() == ibSize(2, 1));
	EXPECT_EQ(std::memcmp(small.GetData().GetData(), kPng, 4), 0);
	EXPECT_TRUE(IsRedFirst(photo, ibSize(2, 1)));
	// …at its own size it is a PNG too: whoever asks for a size draws a PNG and nothing else.
	EXPECT_EQ(std::memcmp(photo.Scale(ibSize(16, 8)).GetData().GetData(), kPng, 4), 0);
	EXPECT_EQ(std::memcmp(photo.ScaleForPrint(ibSize(4, 2)).GetData().GetData(), kPng, 4), 0);
}

// Held upright, a phone's photo lies on its side in the file: turned back, its size and its pixels both.
TEST(Picture, APhotoHeldAnotherWay_IsTurnedBack)
{
	const ibPicture upright = PictureOf(TurnedPhoto(6));
	EXPECT_TRUE(upright.GetSize() == ibSize(8, 16));
	EXPECT_TRUE(IsRedFirst(upright, ibSize(1, 2))) << "its left half is the upper one";
	const ibPicture other = PictureOf(TurnedPhoto(8));
	EXPECT_TRUE(other.GetSize() == ibSize(8, 16));
	EXPECT_FALSE(IsRedFirst(other, ibSize(1, 2)));
	EXPECT_FALSE(IsRedFirst(PictureOf(TurnedPhoto(3)), ibSize(2, 1))) << "upside down: blue is on the left";
	EXPECT_TRUE(PictureOf(TurnedPhoto(1)).GetSize() == ibSize(16, 8));
}

// Bytes cut short are no picture, and nothing past them is read.
TEST(Picture, APhotoCutBeforeItsSize_IsNone)
{
	// Before it says how large it is there is nothing to show; cut after that it is shown as far as it came, as a browser does.
	const size_t frame = kPhoto.find(std::string{ char(0xFF), char(0xC0) });
	ASSERT_NE(frame, std::string::npos);
	for (size_t length = 0; length < frame; length += 7)
		EXPECT_FALSE(PictureOf(kPhoto.substr(0, length)).Scale(ibSize(4, 4)).IsOk()) << length;
	for (size_t length = frame; length < kPhoto.size(); length += 7)
		PictureOf(kPhoto.substr(0, length)).Scale(ibSize(4, 4));
	const std::string turned = TurnedPhoto(6);
	for (size_t length = 2; length < 60; ++length)
		PictureOf(turned.substr(0, length)).GetSize();
}
