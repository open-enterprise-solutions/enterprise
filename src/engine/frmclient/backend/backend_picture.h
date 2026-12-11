#ifndef _FRMCLIENT_BACKEND_PICTURE_H__
#define _FRMCLIENT_BACKEND_PICTURE_H__

#include <wx/bitmap.h>
#include <wx/icon.h>

#include <vector>

#include "core/clsid.h"
#include "core/description/pictureDescription.h"   // ibExternalPictureDescription — a file's picture, carried whole
#include "frmclient/frmclient.h"
#include "frmclient/win/picture.h"   // a picture by its id, as the client has it

struct ibBackendPictureEntry {
	ibString m_name;
	wxBitmap m_data;
	ibPictureId m_id;
};

// A BACKEND PICTURE — the engine's ibBackendPicture (backend/backend_picture.h) as a window of the client's asks it: the
// picture of that id this client has (ibProtocolPicture) — the engine's own, registered in the core as it loads
// (core/picturePredefined.cpp), and the ones the server gave it, asked for by their ids. A file's picture is the
// client's: the file is on its machine, read here and sent whole in the value.
class FRMCLIENT_API ibBackendPicture {
public:
	static bool LoadFromFile(const ibString& strFileName, ibExternalPictureDescription& pictureDesc);
	static wxBitmap CreatePicture(const ibExternalPictureDescription& pictureDesc, const wxSize& size = wxSize(16, 16));

	// The pictures a picture property offers — the engine's, registered in the core.
	static std::vector<ibBackendPictureEntry> GetArrayPicture();

	static wxBitmap GetPicture(ibPictureId id) {
		return ibProtocolPictureById(id);
	}

	static wxIcon GetPictureAsIcon(ibClassId id) {
		wxIcon icon;
		const wxBitmap picture = GetPicture(id);
		if (picture.IsOk())
			icon.CopyFromBitmap(picture);
		return icon;
	}

	// A PICTURE AS A DESCRIPTION SAYS IT — the desktop's. One of the engine's pictures by its number; an application's
	// by its guid, as the server names it (ibBackendPicture::SendPicture) and the client receives it (ibProtocolPicture).
	static wxIcon GetPictureAsIcon(const ibPictureDescription& pictureDesc, const class ibMetaData* WXUNUSED(metaData) = nullptr) {
		if (pictureDesc.m_type == ibPictureType::eFromBackend)
			return GetPictureAsIcon(pictureDesc.m_class_identifier);
		wxIcon icon;
		if (pictureDesc.m_type == ibPictureType::eFromApplication && pictureDesc.m_meta_guid.isValid()) {
			const wxBitmap picture = ibProtocolPicture(pictureDesc.m_meta_guid.str());
			if (picture.IsOk())
				icon.CopyFromBitmap(picture);
		}
		return icon;
	}

	// …and THE PICTURE A DESCRIPTION SAYS as the data itself — the server's (backend/backend_picture.h) as this client has
	// it, for a side that draws it at a size of its own (a sheet's picture chosen in the editor). None: it says none.
	static ibPicture GetServerPicture(const ibPictureDescription& pictureDesc, const class ibMetaData* metaData = nullptr);

	// A PICTURE IN THE SOURCE — its SVG (the splash's), drawn by the core at the size it is shown — none: the text draws
	// nothing.
	static wxImage GetImageFromSvg(const ibString& svg, const wxSize& size);
};

#endif
