#include "core/graphics/picture.h"

#include "core/fileSystem.h"           // ibProgramSubfolder — the faces the program ships
#include "core/graphics/fontFace.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "lodepng.h"

// lunasvg (src/3rdparty/lunasvg, a submodule taken as it is released; its plutovg draws) — the one place SVG is read
// and drawn. What a release of it learns to read, the core draws with nothing changed here (Max, 2026-11-25: "whoever
// keeps the SVG format up, we pull their updates").
#include <lunasvg.h>
// plutovg under it reads photos as well: JPEG, GIF and BMP. Nothing else of it is used here.
#include <plutovg.h>

namespace {

// A PICTURE'S PIXELS — RGBA, 8 bits a channel, rows top down, as LodePNG reads a PNG and writes one and a drawing is
// drawn into.
struct ibPixels {
	std::vector<unsigned char> m_rgba;
	unsigned m_width = 0;
	unsigned m_height = 0;
};

}

// THE BYTES ARE A DRAWING — an SVG's text: the first that is not a space is `<`. A PNG begins with its signature, which
// is not; bytes that are neither are no picture.
static bool IsDrawing(const ibMemoryBuffer& data)
{
	const char* const bytes = static_cast<const char*>(data.GetData());
	for (size_t at = 0; at < data.GetDataLen(); ++at) {
		if (bytes[at] != ' ' && bytes[at] != '\t' && bytes[at] != '\r' && bytes[at] != '\n')
			return bytes[at] == '<';
	}
	return false;
}

// …and its text.
static ibString DrawingOf(const ibMemoryBuffer& data)
{
	return ibString::FromUTF8(static_cast<const char*>(data.GetData()), data.GetDataLen());
}

// THE BYTES ARE A PNG — by its signature.
static bool OpensWith(const ibMemoryBuffer& data, const void* mark, size_t size)
{
	return data.GetDataLen() > size && std::memcmp(data.GetData(), mark, size) == 0;
}

static bool IsPng(const ibMemoryBuffer& data)
{
	static const unsigned char signature[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	return OpensWith(data, signature, sizeof(signature));
}

// WHAT A JPEG SAYS OF ITSELF before its pixels: its size, and which way up it is held - a phone keeps what its sensor saw and says how
// it was turned (the Orientation of its Exif: 1 - as it lies, 2 … 8 - mirrored, turned, both).
struct ibJpegHead {
	ibSize m_size;
	int    m_orientation = 1;
};

static int ReadOrientation(const unsigned char* exif, size_t size)
{
	if (size < 14 || std::memcmp(exif, "Exif\0\0", 6) != 0)
		return 1;
	const unsigned char* const tiff = exif + 6;
	size -= 6;
	const bool little = tiff[0] == 'I';
	const auto two = [tiff, little](size_t at) { return little ? tiff[at] | tiff[at + 1] << 8 : tiff[at] << 8 | tiff[at + 1]; };
	const auto four = [&two, little](size_t at) { return little ? size_t(two(at)) | size_t(two(at + 2)) << 16 : size_t(two(at)) << 16 | size_t(two(at + 2)); };
	const size_t list = four(4);
	if (list > size - 2)
		return 1;
	for (size_t at = list + 2, left = size_t(two(list)); left > 0 && at + 12 <= size; at += 12, --left)
		if (two(at) == 0x0112)
			return two(at + 8) >= 1 && two(at + 8) <= 8 ? two(at + 8) : 1;
	return 1;
}

static ibJpegHead ReadJpegHead(const ibMemoryBuffer& data)
{
	ibJpegHead head;
	const unsigned char* const bytes = static_cast<const unsigned char*>(data.GetData());
	const size_t length = data.GetDataLen();
	if (length < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8)
		return head;
	for (size_t at = 2; at + 4 <= length && bytes[at] == 0xFF;) {
		const unsigned char marker = bytes[at + 1];
		if (marker == 0xFF) {   // filling before a marker
			++at;
			continue;
		}
		const size_t segment = size_t(bytes[at + 2]) << 8 | bytes[at + 3];   // its own two bytes in it
		if (segment < 2 || at + 2 + segment > length)
			break;
		const unsigned char* const body = bytes + at + 4;
		if (marker == 0xE1) {
			head.m_orientation = ReadOrientation(body, segment - 2);
		}
		else if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {   // a frame's head
			if (segment >= 7)
				head.m_size = ibSize(body[3] << 8 | body[4], body[1] << 8 | body[2]);
			break;
		}
		at += 2 + segment;
	}
	return head;
}

// The pixels turned the way the photo was held.
static ibPixels TurnPixels(ibPixels source, int orientation)
{
	if (orientation <= 1)
		return source;
	const unsigned w = source.m_width, h = source.m_height;
	ibPixels target;
	target.m_width = orientation >= 5 ? h : w;
	target.m_height = orientation >= 5 ? w : h;
	target.m_rgba.resize(source.m_rgba.size());
	for (unsigned y = 0; y < target.m_height; ++y) {
		for (unsigned x = 0; x < target.m_width; ++x) {
			unsigned sx = x, sy = y;
			switch (orientation) {
			case 2: sx = w - 1 - x; break;
			case 3: sx = w - 1 - x; sy = h - 1 - y; break;
			case 4: sy = h - 1 - y; break;
			case 5: sx = y; sy = x; break;
			case 6: sx = y; sy = h - 1 - x; break;
			case 7: sx = w - 1 - y; sy = h - 1 - x; break;
			case 8: sx = w - 1 - y; sy = x; break;
			}
			std::memcpy(&target.m_rgba[(size_t(y) * target.m_width + x) * 4], &source.m_rgba[(size_t(sy) * w + sx) * 4], 4);
		}
	}
	return target;
}

// THE BYTES ARE A PHOTO'S — a JPEG's, a GIF's, a BMP's, by the mark each opens with. Asked before its reader is: that one tries every
// format it knows, and takes nearly any bytes for a TGA, which has no mark.
static bool IsPhoto(const ibMemoryBuffer& data)
{
	constexpr unsigned char jpeg[] = { 0xFF, 0xD8, 0xFF };
	return OpensWith(data, jpeg, sizeof(jpeg)) || OpensWith(data, "GIF8", 4) || OpensWith(data, "BM", 2);
}

bool ibPicture::CanRead(const ibMemoryBuffer& data)
{
	return IsPng(data) || IsPhoto(data) || OpensWith(data, "<svg", 4) || OpensWith(data, "<?xml", 5);
}

// …its pixels: a GIF's first.
static bool DecodePhoto(const ibMemoryBuffer& data, ibPixels& pixels)
{
	if (!IsPhoto(data))
		return false;
	const std::unique_ptr<plutovg_surface_t, decltype(&plutovg_surface_destroy)> surface(
		plutovg_surface_load_from_image_data(data.GetData(), int(data.GetDataLen())), &plutovg_surface_destroy);
	if (surface == nullptr)
		return false;
	pixels.m_width = unsigned(plutovg_surface_get_width(surface.get()));
	pixels.m_height = unsigned(plutovg_surface_get_height(surface.get()));
	pixels.m_rgba.resize(size_t(pixels.m_width) * pixels.m_height * 4);
	plutovg_convert_argb_to_rgba(pixels.m_rgba.data(), plutovg_surface_get_data(surface.get()), int(pixels.m_width), int(pixels.m_height),
		plutovg_surface_get_stride(surface.get()));
	pixels = TurnPixels(std::move(pixels), ReadJpegHead(data).m_orientation);
	return true;
}

static bool DecodePixels(const ibMemoryBuffer& data, ibPixels& pixels)
{
	if (data.IsEmpty() || IsDrawing(data))
		return false;
	return IsPng(data) ? lodepng::decode(pixels.m_rgba, pixels.m_width, pixels.m_height,
		static_cast<const unsigned char*>(data.GetData()), data.GetDataLen()) == 0 : DecodePhoto(data, pixels);
}

static ibPicture EncodePixels(const ibPixels& pixels)
{
	std::vector<unsigned char> png;
	if (lodepng::encode(png, pixels.m_rgba, pixels.m_width, pixels.m_height) != 0)
		return ibPicture();
	return ibPicture(ibMemoryBuffer(png.data(), png.size()));
}

// EVERY PIXEL OF THE SIZE ASKED IS THE AVERAGE OF THE AREA IT COVERS — each source pixel weighted by how much of it lies
// inside, and its colour by its alpha as well, so a transparent pixel's colour does not bleed into its neighbours'.
static ibPixels ResampleArea(const ibPixels& source, unsigned width, unsigned height)
{
	ibPixels target;
	target.m_rgba.resize(size_t(width) * height * 4);
	target.m_width = width;
	target.m_height = height;
	const double scaleX = double(source.m_width) / width;
	const double scaleY = double(source.m_height) / height;
	for (unsigned y = 0; y < height; ++y) {
		const double top = y * scaleY, bottom = top + scaleY;
		for (unsigned x = 0; x < width; ++x) {
			const double left = x * scaleX, right = left + scaleX;
			double red = 0, green = 0, blue = 0, alpha = 0, area = 0;
			for (unsigned sy = unsigned(top); sy < source.m_height && sy < bottom; ++sy) {
				const double coverY = std::min(bottom, sy + 1.0) - std::max(top, double(sy));
				for (unsigned sx = unsigned(left); sx < source.m_width && sx < right; ++sx) {
					const double cover = coverY * (std::min(right, sx + 1.0) - std::max(left, double(sx)));
					const unsigned char* const pixel = &source.m_rgba[(size_t(sy) * source.m_width + sx) * 4];
					const double weight = cover * pixel[3];
					red += weight * pixel[0];
					green += weight * pixel[1];
					blue += weight * pixel[2];
					alpha += weight;
					area += cover;
				}
			}
			unsigned char* const pixel = &target.m_rgba[(size_t(y) * width + x) * 4];
			if (alpha > 0) {
				pixel[0] = (unsigned char)std::lround(red / alpha);
				pixel[1] = (unsigned char)std::lround(green / alpha);
				pixel[2] = (unsigned char)std::lround(blue / alpha);
			}
			pixel[3] = area > 0 ? (unsigned char)std::lround(alpha / area) : 0;
		}
	}
	return target;
}

ibPicture ibPicture::FromSvg(const ibString& svg)
{
	const std::string text = svg.ToUtf8();
	const ibMemoryBuffer data(text.data(), text.size());
	return IsDrawing(data) ? ibPicture(data) : ibPicture();
}

// THE FACES THE PROGRAM SHIPS (fonts/), known to whoever draws an SVG's letters: a server may have none of its own, and a
// drawing with letters lost them there without a word. The machine's own faces lunasvg finds itself.
static void LoadShippedFaces()
{
	static const bool loaded = [] {
		std::vector<ibFontFace> faces;
		ibReadFontFaces(ibProgramSubfolder(ibT("fonts")), faces);
		for (const ibFontFace& face : faces)
			lunasvg_add_font_face_from_file(face.m_family.ToUtf8().c_str(), face.m_weight >= 600, face.m_italic, face.m_path.ToUtf8().c_str());
		return true;
	}();
	(void)loaded;
}

// The drawing in pixels of the size asked: over the whole of it, or — `fitted` — whole from the top left corner, one scale
// both ways, its sides kept.
static ibPicture DrawSvg(const ibString& svg, const ibSize& size, bool fitted)
{
	if (size.m_width <= 0 || size.m_height <= 0)
		return ibPicture();
	if (svg.Find(ibT("<text")) != ibNOT_FOUND)
		LoadShippedFaces();

	const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(svg.ToUtf8());

	// A text that is not SVG reads as nothing, or as an image of no size.
	if (document == nullptr || document->width() <= 0 || document->height() <= 0)
		return ibPicture();

	lunasvg::Bitmap bitmap(size.m_width, size.m_height);
	if (bitmap.isNull())
		return ibPicture();
	const float across = size.m_width / document->width(), down = size.m_height / document->height();
	const float scale = std::min(across, down);
	document->render(bitmap, lunasvg::Matrix(fitted ? scale : across, 0, 0, fitted ? scale : down, 0, 0));
	bitmap.convertToRGBA();   // its premultiplied ARGB words, as RGBA bytes

	ibPixels pixels;
	pixels.m_width = unsigned(size.m_width);
	pixels.m_height = unsigned(size.m_height);
	pixels.m_rgba.resize(size_t(pixels.m_width) * pixels.m_height * 4);
	for (unsigned row = 0; row < pixels.m_height; ++row)
		std::memcpy(&pixels.m_rgba[size_t(row) * pixels.m_width * 4], bitmap.data() + size_t(row) * bitmap.stride(),
			size_t(pixels.m_width) * 4);

	// 🛑 NOTHING DRAWN IS NO PICTURE, not a transparent square: the reader passes over what it does not know — filters,
	// animation — without a word, and a picture that shows nothing would be taken as set.
	bool visible = false;
	for (size_t at = 3; at < pixels.m_rgba.size() && !visible; at += 4)
		visible = pixels.m_rgba[at] != 0;
	return visible ? EncodePixels(pixels) : ibPicture();
}

ibPicture ibPicture::FromSvg(const ibString& svg, const ibSize& size)
{
	return DrawSvg(svg, size, /*fitted*/ true);
}

ibSize ibPicture::GetSize() const
{
	if (IsDrawing(m_data)) {
		const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(
			static_cast<const char*>(m_data.GetData()), m_data.GetDataLen());
		return document != nullptr ? ibSize(int(std::lround(document->width())), int(std::lround(document->height())))
			: ibSize();
	}
	if (IsPng(m_data)) {
		unsigned width = 0, height = 0;
		lodepng::State state;
		return lodepng_inspect(&width, &height, &state, static_cast<const unsigned char*>(m_data.GetData()), m_data.GetDataLen()) == 0
			? ibSize(int(width), int(height)) : ibSize();
	}
	// A JPEG says it before its pixels - as it is held; a GIF and a BMP, small as they are, are read.
	const ibJpegHead jpeg = ReadJpegHead(m_data);
	if (jpeg.m_size.m_width > 0)
		return jpeg.m_orientation >= 5 ? ibSize(jpeg.m_size.m_height, jpeg.m_size.m_width) : jpeg.m_size;
	ibPixels pixels;
	return DecodePixels(m_data, pixels) ? ibSize(int(pixels.m_width), int(pixels.m_height)) : ibSize();
}

ibPicture ibPicture::Scale(const ibSize& size) const
{
	if (size.m_width <= 0 || size.m_height <= 0)
		return ibPicture();
	if (IsDrawing(m_data))
		return DrawSvg(DrawingOf(m_data), size, /*fitted*/ false);
	if (IsPng(m_data) && GetSize() == size)
		return *this;

	ibPixels pixels;
	if (!DecodePixels(m_data, pixels))
		return ibPicture();
	return EncodePixels(ResampleArea(pixels, unsigned(size.m_width), unsigned(size.m_height)));
}

ibPicture ibPicture::ScaleForPrint(const ibSize& size) const
{
	if (IsDrawing(m_data))
		return Scale(ibSize(size.m_width * 4, size.m_height * 4));
	const ibSize twice(size.m_width * 2, size.m_height * 2), own = GetSize();
	// A photo as fine as paper shows it and no finer: whole, a PNG of it is many times its own bytes.
	if (!IsPng(m_data))
		return Scale(ibSize(std::min(own.m_width, size.m_width * 3), std::min(own.m_height, size.m_height * 3)));
	return own.m_width >= twice.m_width && own.m_height >= twice.m_height ? *this : Scale(twice);
}

ibString ibPicture::ToSvg(size_t mostRects) const
{
	if (IsDrawing(m_data))
		return DrawingOf(m_data);

	ibPixels pixels;
	if (!DecodePixels(m_data, pixels))
		return ibString();
	const int width = int(pixels.m_width), height = int(pixels.m_height);

	// Alpha in the top byte, so a colour and its transparency are one key.
	const auto colourAt = [&pixels](int at) -> std::uint32_t {
		const unsigned char* const pixel = &pixels.m_rgba[size_t(at) * 4];
		return ((std::uint32_t)pixel[3] << 24) | ((std::uint32_t)pixel[0] << 16)
			| ((std::uint32_t)pixel[1] << 8) | (std::uint32_t)pixel[2];
	};

	struct Rect { int x, y, w, h; std::uint32_t colour; };
	std::vector<Rect> done, open;   // `open` reach the row above, sorted by x

	for (int y = 0; y < height; ++y) {

		std::vector<Rect> next;
		size_t above = 0;

		for (int x = 0; x < width; ) {

			const std::uint32_t colour = colourAt(y * width + x);
			int end = x + 1;
			while (end < width && colourAt(y * width + end) == colour)
				++end;

			if ((colour >> 24) != 0) {   // fully transparent is simply not drawn

				while (above < open.size() && open[above].x < x)
					done.push_back(open[above++]);

				if (above < open.size() && open[above].x == x && open[above].w == end - x
					&& open[above].colour == colour) {
					Rect grown = open[above++];
					grown.h++;
					next.push_back(grown);
				}
				else {
					next.push_back({ x, y, end - x, 1, colour });
				}
			}

			x = end;
		}

		while (above < open.size())
			done.push_back(open[above++]);
		open.swap(next);

		if (done.size() + open.size() > mostRects)
			return ibString();
	}

	done.insert(done.end(), open.begin(), open.end());

	// ONE PATH PER COLOUR, in the order the colours are first met.
	std::vector<std::uint32_t> order;
	std::unordered_map<std::uint32_t, ibString> paths;

	for (const Rect& rect : done) {
		const auto [found, inserted] = paths.try_emplace(rect.colour);
		if (inserted)
			order.push_back(rect.colour);
		found->second << ibString::Format(ibT("M%d %dh%dv%dh-%dz"), rect.x, rect.y, rect.w, rect.h, rect.w);
	}

	ibString svg = ibString::Format(ibT("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
		"viewBox=\"0 0 %d %d\">\n"), width, height, width, height);

	for (const std::uint32_t colour : order) {
		svg << ibString::Format(ibT("<path fill=\"#%06x\""), (unsigned int)(colour & 0xFFFFFF));

		// In thousandths, so the point is a point whatever the locale says.
		const unsigned int opacity = colour >> 24;
		if (opacity != 255)
			svg << ibString::Format(ibT(" fill-opacity=\"0.%03u\""), (opacity * 1000 + 127) / 255);

		svg << ibT(" d=\"") << paths[colour] << ibT("\"/>\n");
	}

	svg << ibT("</svg>");
	return svg;
}
