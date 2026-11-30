//
// ResourcesLinux.h (Linux engine host): the resources rc.exe links into
// Shareaza.exe on Windows.
//
// tools/rc2res.py generates the tables at build time from Shareaza.rc and
// Res/Shareaza.rc2: every string of the string table, and the HTML, XSL,
// GZIP and PNG resources and the main icon as bytes. ResourcesLinux.cpp
// looks them up for LoadString, LoadHTML and the web remote.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include <cstddef>

namespace LinuxResources {

struct StringEntry
{
	unsigned int	nID;
	const wchar_t*	pszText;
};

struct BlobEntry
{
	unsigned int			nID;
	const char*				pszType;	// "HTML", "XSL", "GZIP" (gzip data), "PNG", "ICOFILE" (an .ico file)
	const unsigned char*	pData;
	size_t					nSize;
};

// Sorted by ID (generated)
extern const StringEntry	Strings[];
extern const size_t			StringCount;
extern const BlobEntry		Blobs[];
extern const size_t			BlobCount;

// The text of a string table entry, or NULL
const wchar_t*		FindString(unsigned int nID);
// The resource with nID of the type, or NULL
const BlobEntry*	FindBlob(unsigned int nID, const char* pszType);

} // namespace LinuxResources
