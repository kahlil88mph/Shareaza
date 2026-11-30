//
// MetadataLinux.cpp (Linux engine host): the library builder's metadata
// from native libraries (linux/media), where Windows asks its property
// system and the metadata plugins.
//
// - ExtractProperties (Windows: the shell's IPropertyStore): pictures
//   (size and colours), audio (tags, length, bit rate) and video (size,
//   codec, frame rate, length) through the image decoders and FFmpeg.
// - ExtractPluginMetadata (Windows: the LibraryBuilder plugins): archives
//   through libarchive, as ZIPBuilder, 7ZipBuilder and RARBuilder list them,
//   and Office Open XML and OpenDocument properties, as DocumentReader reads
//   them.
//
// The built-in extractors (ID3, APE, OGG, AVI, PDF...) run between the two,
// as on Windows; each merges into what came before.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "LibraryBuilder.h"
#include "LibraryBuilderInternals.h"
#include "LibraryBuilderPlugins.h"
#include "Schema.h"
#include "SchemaCache.h"
#include "XML.h"
#include "../media/Media.h"

namespace {

std::string Extension(const CString& strPath)
{
	CString strType = PathFindExtension( strPath );
	strType.MakeLower();
	return std::string( (LPCSTR)CT2A( strType ) );
}

CString FromUTF8(const std::string& s)
{
	return UTF8Decode( s.c_str(), (int)s.size() );
}

// The schema's singular element (<audio>, <wordprocessing>...) with the
// attributes; SubmitMetadata takes it and validates it against the schema.
int Submit(DWORD nIndex, LPCTSTR pszSchemaURI, const media::Attributes& attrs)
{
	if ( attrs.empty() )
		return 0;
	CSchemaPtr pSchema = SchemaCache.Get( pszSchemaURI );
	if ( ! pSchema )
		return 0;
	CXMLElement* pXML = new CXMLElement( NULL, pSchema->m_sSingular );
	for ( const auto& attr : attrs )
		pXML->AddAttribute( FromUTF8( attr.first ), FromUTF8( attr.second ) );
	return LibraryBuilder.SubmitMetadata( nIndex, pszSchemaURI, pXML );
}

// As GFLLibraryBuilder names them, within the image schema's choices.
const char* Colours(const media::Image& image)
{
	if ( image.greyscale )
		return "Greyscale";
	if ( image.bitsPerPixel <= 0 )
		return NULL;
	if ( image.bitsPerPixel <= 4 )
		return "16";
	if ( image.bitsPerPixel <= 8 )
		return "256";
	if ( image.bitsPerPixel <= 16 )
		return "64K";
	return "16.7M";
}

//////////////////////////////////////////////////////////////////////
// Office Open XML and OpenDocument

struct DocumentType
{
	const char*	pszExt;
	LPCTSTR		pszSchema;
	const char*	pszFormat;	// as DocumentReader names it
	bool		bOpenDocument;
};

const DocumentType* FindDocumentType(const std::string& ext)
{
	static const DocumentType types[] =
	{
		{ ".docx", CSchema::uriDocument, "Microsoft Word", false },
		{ ".docm", CSchema::uriDocument, "Microsoft Word", false },
		{ ".dotx", CSchema::uriDocument, "Microsoft Word", false },
		{ ".dotm", CSchema::uriDocument, "Microsoft Word", false },
		{ ".xlsx", CSchema::uriSpreadsheet, "Microsoft Excel", false },
		{ ".xlsm", CSchema::uriSpreadsheet, "Microsoft Excel", false },
		{ ".xltx", CSchema::uriSpreadsheet, "Microsoft Excel", false },
		{ ".xltm", CSchema::uriSpreadsheet, "Microsoft Excel", false },
		{ ".pptx", CSchema::uriPresentation, "Microsoft PowerPoint", false },
		{ ".pptm", CSchema::uriPresentation, "Microsoft PowerPoint", false },
		{ ".potx", CSchema::uriPresentation, "Microsoft PowerPoint", false },
		{ ".ppsx", CSchema::uriPresentation, "Microsoft PowerPoint", false },
		{ ".odt", CSchema::uriDocument, "OpenDocument Text", true },
		{ ".ott", CSchema::uriDocument, "OpenDocument Text Template", true },
		{ ".sxw", CSchema::uriDocument, "OpenOffice.org 1.0 Text Document", true },
		{ ".stw", CSchema::uriDocument, "OpenOffice.org 1.0 Text Document Template", true },
		{ ".ods", CSchema::uriSpreadsheet, "OpenDocument Spreadsheet", true },
		{ ".ots", CSchema::uriSpreadsheet, "OpenDocument Spreadsheet Template", true },
		{ ".sxc", CSchema::uriSpreadsheet, "OpenOffice.org 1.0 Spreadsheet", true },
		{ ".stc", CSchema::uriSpreadsheet, "OpenOffice.org 1.0 Spreadsheet Template", true },
		{ ".odp", CSchema::uriPresentation, "OpenDocument Presentation", true },
		{ ".otp", CSchema::uriPresentation, "OpenDocument Presentation Template", true },
		{ ".sxi", CSchema::uriPresentation, "OpenOffice.org 1.0 Presentation", true },
		{ ".sti", CSchema::uriPresentation, "OpenOffice.org 1.0 Presentation Template", true },
	};
	for ( const DocumentType& type : types )
		if ( ext == type.pszExt )
			return &type;
	return NULL;
}

CXMLElement* ParseMember(const std::string& strPath, const char* pszMember)
{
	std::string data;
	if ( ! media::ReadZipMember( strPath, pszMember, data ) || data.empty() )
		return NULL;
	return CXMLElement::FromBytes( reinterpret_cast< BYTE* >( &data[ 0 ] ), (DWORD)data.size(), TRUE );
}

// An element's name without its namespace prefix ("dc:title" -> "title").
CString LocalName(const CXMLElement* pElement)
{
	CString strName = pElement->GetName();
	const int nColon = strName.Find( _T(':') );
	return nColon >= 0 ? strName.Mid( nColon + 1 ) : strName;
}

// The children of pParent, by local name, with their text.
void Children(const CXMLElement* pParent, CAtlList< std::pair< CString, CString > >& oList)
{
	for ( POSITION pos = pParent ? pParent->GetElementIterator() : NULL; pos; )
	{
		const CXMLElement* pChild = pParent->GetNextElement( pos );
		CString strValue = pChild->GetValue();
		strValue.Trim();
		oList.AddTail( std::make_pair( LocalName( pChild ), strValue ) );
	}
}

void Set(media::Attributes& attrs, const char* pszName, const CString& strValue)
{
	if ( strValue.IsEmpty() )
		return;
	for ( auto& attr : attrs )
		if ( attr.first == pszName )
		{
			attr.second = (LPCSTR)UTF8Encode( strValue );
			return;
		}
	attrs.emplace_back( pszName, std::string( (LPCSTR)UTF8Encode( strValue ) ) );
}

// "12" if it is a positive number
CString Count(const CString& strValue)
{
	return _tcstol( strValue, NULL, 10 ) > 0 ? strValue : CString();
}

bool ReadOfficeOpenXML(const std::string& strPath, const DocumentType& type, media::Attributes& attrs)
{
	CAutoPtr< CXMLElement > pCore( ParseMember( strPath, "docProps/core.xml" ) );
	CAutoPtr< CXMLElement > pApp( ParseMember( strPath, "docProps/app.xml" ) );
	if ( ! pCore && ! pApp )
		return false;

	CAtlList< std::pair< CString, CString > > oList;
	Children( pCore, oList );
	for ( POSITION pos = oList.GetHeadPosition(); pos; )
	{
		const std::pair< CString, CString >& item = oList.GetNext( pos );
		if ( item.first == _T("title") )			Set( attrs, "title", item.second );
		else if ( item.first == _T("creator") )		Set( attrs, "author", item.second );
		else if ( item.first == _T("subject") )		Set( attrs, "subject", item.second );
		else if ( item.first == _T("keywords") )	Set( attrs, "keywords", item.second );
		else if ( item.first == _T("description") )	Set( attrs, "comments", item.second );
		else if ( item.first == _T("revision") )	Set( attrs, "revision", item.second );
	}

	oList.RemoveAll();
	Children( pApp, oList );
	for ( POSITION pos = oList.GetHeadPosition(); pos; )
	{
		const std::pair< CString, CString >& item = oList.GetNext( pos );
		if ( item.first == _T("Pages") && type.pszSchema == CSchema::uriDocument )
			Set( attrs, "pages", Count( item.second ) );
		else if ( item.first == _T("Slides") && type.pszSchema == CSchema::uriPresentation )
			Set( attrs, "slides", Count( item.second ) );
		else if ( item.first == _T("AppVersion") )
			Set( attrs, "formatVersion", item.second );
	}
	return true;
}

bool ReadOpenDocument(const std::string& strPath, const DocumentType& type, media::Attributes& attrs)
{
	CAutoPtr< CXMLElement > pRoot( ParseMember( strPath, "meta.xml" ) );
	if ( ! pRoot )
		return false;
	CXMLElement* pMeta = NULL;
	for ( POSITION pos = pRoot->GetElementIterator(); pos && ! pMeta; )
	{
		CXMLElement* pChild = pRoot->GetNextElement( pos );
		if ( LocalName( pChild ) == _T("meta") )
			pMeta = pChild;
	}
	if ( ! pMeta )
		return false;

	CString strKeywords, strCreator, strInitialCreator;
	for ( POSITION pos = pMeta->GetElementIterator(); pos; )
	{
		CXMLElement* pChild = pMeta->GetNextElement( pos );
		const CString strName = LocalName( pChild );
		CString strValue = pChild->GetValue();
		strValue.Trim();
		if ( strName == _T("title") )				Set( attrs, "title", strValue );
		else if ( strName == _T("subject") )		Set( attrs, "subject", strValue );
		else if ( strName == _T("description") )	Set( attrs, "comments", strValue );
		else if ( strName == _T("creator") )		strCreator = strValue;
		else if ( strName == _T("initial-creator") )	strInitialCreator = strValue;
		else if ( strName == _T("editing-cycles") )	Set( attrs, "revision", strValue );
		else if ( strName == _T("keyword") || strName == _T("keywords") )
		{
			if ( strValue.GetLength() )
				strKeywords += ( strKeywords.IsEmpty() ? _T("") : _T(", ") ) + strValue;
		}
		else if ( strName == _T("document-statistic") )
		{
			const CString strPages = Count( pChild->GetAttributeValue( _T("meta:page-count") ) );
			if ( type.pszSchema == CSchema::uriDocument )
				Set( attrs, "pages", strPages );
			else if ( type.pszSchema == CSchema::uriPresentation )
				Set( attrs, "slides", strPages );
		}
	}
	Set( attrs, "author", strInitialCreator.GetLength() ? strInitialCreator : strCreator );
	Set( attrs, "keywords", strKeywords );
	return true;
}

} // namespace

//////////////////////////////////////////////////////////////////////
// CLibraryBuilderInternals: what Windows' property system would say

bool CLibraryBuilderInternals::ExtractProperties(DWORD nIndex, const CString& strPath)
{
	if ( ! Settings.Library.ScanProperties )
		return false;

	const std::string ext = Extension( strPath );
	const std::string path = compat::ToNativePath( strPath );

	if ( media::IsImageType( ext ) )
	{
		media::Image image;
		if ( ! media::LoadImageFile( path, true, false, image ) )
			return false;
		media::Attributes attrs;
		attrs.emplace_back( "width", std::to_string( image.width ) );
		attrs.emplace_back( "height", std::to_string( image.height ) );
		if ( const char* pszColours = Colours( image ) )
			attrs.emplace_back( "colors", pszColours );
		return Submit( nIndex, CSchema::uriImage, attrs ) != 0;
	}

	if ( media::IsAudioType( ext ) || media::IsVideoType( ext ) )
	{
		media::Attributes attrs;
		const std::string kind = media::ReadMediaInfo( path, attrs );
		if ( kind == "audio" )
			return Submit( nIndex, CSchema::uriAudio, attrs ) != 0;
		if ( kind == "video" )
			return Submit( nIndex, CSchema::uriVideo, attrs ) != 0;
	}

	return false;
}

//////////////////////////////////////////////////////////////////////
// CLibraryBuilderPlugins: what the LibraryBuilder plugins would say

bool CLibraryBuilderPlugins::ExtractPluginMetadata(DWORD nIndex, const CString& strPath)
{
	const std::string ext = Extension( strPath );
	const std::string path = compat::ToNativePath( strPath );

	if ( const DocumentType* pType = FindDocumentType( ext ) )
	{
		media::Attributes attrs;
		const bool bRead = pType->bOpenDocument
			? ReadOpenDocument( path, *pType, attrs )
			: ReadOfficeOpenXML( path, *pType, attrs );
		if ( ! bRead )
			return false;
		attrs.emplace_back( "format", pType->pszFormat );
		return Submit( nIndex, pType->pszSchema, attrs ) != 0;
	}

	if ( media::IsArchiveType( ext ) )
	{
		media::Attributes attrs;
		if ( ! media::ReadArchiveInfo( path, attrs ) )
			return false;
		return Submit( nIndex, CSchema::uriArchive, attrs ) != 0;
	}

	return false;
}
