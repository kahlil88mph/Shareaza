//
// Media.h (Linux engine host): image codecs, audio and video probing, and
// archive reading, from native libraries. They stand in for Shareaza's
// Windows plugins (ImageServices, GFLImageServices, MediaImageServices,
// MediaLibraryBuilder, ZIPBuilder, 7ZipBuilder, RARBuilder, DocumentReader),
// which are COM objects.
//
// Plain C++ with no Windows types, so the libraries' headers never meet the
// compatibility layer's macros. Strings are UTF-8 and paths are native.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace media {

// An image the way CImageFile keeps one: top-down rows of 1 (grey), 3 (RGB)
// or 4 (RGBA) bytes per pixel, each row padded to a multiple of 4 bytes.
struct Image
{
	int width = 0;
	int height = 0;
	int components = 0;
	int bitsPerPixel = 0;		// of the source, for the "colors" metadata
	bool greyscale = false;		// the source has no colour
	std::vector< uint8_t > pixels;	// empty after a scan

	static size_t Pitch(int width, int components) { return ( (size_t)width * components + 3 ) & ~(size_t)3; }
	size_t Pitch() const { return Pitch( width, components ); }
};

// The largest image decoded, in pixels (larger ones are only scanned).
const uint64_t MaxPixels = 100000000;

// Decode an image file held in memory: JPEG, PNG, GIF (the first frame), BMP,
// WebP or TIFF, recognised by its first bytes. A scan only reads the size.
// With partialOk a truncated JPEG still decodes (the missing rows are grey).
bool DecodeImage(const uint8_t* data, size_t length, bool scanOnly, bool partialOk, Image& image);

// Decode an image file, or take a picture from a video or audio file: its
// cover art if it has one, otherwise a frame a tenth of the way in.
bool LoadImageFile(const std::string& path, bool scanOnly, bool partialOk, Image& image);

// Encode as JPEG (".jpg", ".jpeg", ".jpe", ".jfif") or PNG (".png"), chosen by
// extension. Quality (1-100) applies to JPEG.
bool EncodeImage(const Image& image, const std::string& type, int quality, std::vector< uint8_t >& out);

// Whether an extension (".jpg", lower case) names a picture, a video or an
// audio file LoadImageFile can take a picture from.
bool IsImageType(const std::string& ext);
bool IsVideoType(const std::string& ext);
bool IsAudioType(const std::string& ext);
bool IsArchiveType(const std::string& ext);

// Metadata as Shareaza's schemas name it: attribute name and value.
typedef std::vector< std::pair< std::string, std::string > > Attributes;

// Audio and video files through FFmpeg. Fills the attributes of the audio
// or video schema; the result says which ("audio", "video" or "" if
// neither).
std::string ReadMediaInfo(const std::string& path, Attributes& attrs);

// Archives through libarchive: the archive schema's files, folders,
// encrypted and unpackedsize, as the ZIP and RAR plugins write them.
// Returns false if the file cannot be read as an archive.
bool ReadArchiveInfo(const std::string& path, Attributes& attrs);

// One member of a ZIP file (an Office Open XML or OpenDocument part), at
// most maxSize bytes. Returns false if the file or member is missing.
bool ReadZipMember(const std::string& path, const std::string& name, std::string& out, size_t maxSize = 4 << 20);

} // namespace media
