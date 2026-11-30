//
// ImageFile.cpp (Linux engine host): CImageFile over linux/media, where
// Windows goes through ImageServices to the image plugins (and GDI+).
//
// Same pixel layout as on Windows (rows padded to 4 bytes, RGB order, 1, 3
// or 4 components) and the same archive format, so thumbnail caches and
// download files carry the same images. FitTo, Resample, EnsureRGB and
// SwapRGB are Windows' own code.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "Buffer.h"
#include "HttpRequest.h"
#include "ImageFile.h"
#include "../media/Media.h"

#include <fstream>

CImageFile::CImageFile()
	: m_bScanned( FALSE ), m_nWidth( 0 ), m_nHeight( 0 ), m_nComponents( 0 ), m_pImage( NULL ), m_nFlags( 0 )
{
}

CImageFile::~CImageFile()
{
	Clear();
}

void CImageFile::Clear()
{
	delete [] m_pImage;
	m_bScanned = FALSE;
	m_nWidth = m_nHeight = 0;
	m_nComponents = 0;
	m_pImage = NULL;
	m_nFlags = 0;
}

static std::string TypeOf(LPCTSTR pszType)
{
	CString strType( pszType ? pszType : _T("") );
	const int nDot = strType.ReverseFind( _T('.') );
	if ( nDot >= 0 )
		strType = strType.Mid( nDot );
	strType.MakeLower();
	return std::string( (LPCSTR)CT2A( strType ) );
}

BOOL CImageFile::Take(media::Image& image, BOOL bScanOnly)
{
	m_bScanned		= TRUE;
	m_nWidth		= image.width;
	m_nHeight		= image.height;
	m_nComponents	= image.components;
	if ( bScanOnly )
		return TRUE;
	if ( image.pixels.size() != image.Pitch() * image.height )
	{
		Clear();
		return FALSE;
	}
	m_pImage = new BYTE[ image.pixels.size() ];
	memcpy( m_pImage, image.pixels.data(), image.pixels.size() );
	return TRUE;
}

// The type is a hint on Windows (it picks the plugin); the decoders here
// recognise the format by its first bytes.
BOOL CImageFile::LoadFromMemory(LPCTSTR /*pszType*/, LPCVOID pData, DWORD nLength, BOOL bScanOnly, BOOL bPartialOk)
{
	Clear();
	media::Image image;
	if ( ! media::DecodeImage( static_cast< const uint8_t* >( pData ), nLength, bScanOnly != FALSE, bPartialOk != FALSE, image ) )
		return FALSE;
	return Take( image, bScanOnly );
}

// Picture files, and the cover art or a frame of audio and video files.
BOOL CImageFile::LoadFromFile(LPCTSTR pszFile, BOOL bScanOnly, BOOL bPartialOk)
{
	Clear();
	if ( ! pszFile || ! *pszFile )
		return FALSE;
	media::Image image;
	if ( ! media::LoadImageFile( compat::ToNativePath( pszFile ), bScanOnly != FALSE, bPartialOk != FALSE, image ) )
		return FALSE;
	return Take( image, bScanOnly );
}

// As on Windows.
BOOL CImageFile::LoadFromURL(LPCTSTR pszURL)
{
	Clear();

	BOOL bLoaded = FALSE;
	CHttpRequest pImageFetcher;

	if ( !pImageFetcher.SetURL( pszURL ) )
		return FALSE;
	pImageFetcher.LimitContentLength( Settings.Search.MaxPreviewLength * 100 );

	if ( !pImageFetcher.Execute( TRUE ) )
		return FALSE;
	while ( pImageFetcher.IsPending() )
		Sleep( 50 );

	if ( pImageFetcher.GetStatusSuccess() )
	{
		CString strMIME = pImageFetcher.GetHeader( L"Content-Type" );

		if ( strMIME.CompareNoCase( L"image/jpeg" ) != 0 &&
			 strMIME.CompareNoCase( L"image/gif" ) != 0 &&
			 strMIME.CompareNoCase( L"image/bmp" ) != 0 &&
			 strMIME.CompareNoCase( L"image/png" ) != 0 )
		{
			theApp.Message( MSG_DEBUG, L"Preview failed: unacceptable content type." );
			return FALSE;
		}

		CBuffer* pBuffer = pImageFetcher.GetResponseBuffer();
		if ( pBuffer )
		{
			strMIME.Replace( '/', '.' );
			bLoaded = LoadFromMemory( strMIME, (LPVOID)pBuffer->m_pBuffer, pBuffer->m_nLength );
			if ( bLoaded )
				m_nFlags |= idRemote;
		}
	}

	return bLoaded;
}

static bool Encode(const CImageFile& file, LPCTSTR pszType, int nQuality, std::vector< uint8_t >& out)
{
	media::Image image;
	image.width = file.m_nWidth;
	image.height = file.m_nHeight;
	image.components = (int)file.m_nComponents;
	if ( ! file.IsLoaded() || image.width <= 0 || image.height <= 0 )
		return false;
	image.pixels.assign( file.m_pImage, file.m_pImage + image.Pitch() * image.height );
	return media::EncodeImage( image, TypeOf( pszType ), nQuality, out );
}

// JPEG or PNG, in a buffer from new[] (callers delete[] it).
BOOL CImageFile::SaveToMemory(LPCTSTR pszType, int nQuality, LPBYTE* ppBuffer, DWORD* pnLength)
{
	if ( ppBuffer ) *ppBuffer = NULL;
	if ( pnLength ) *pnLength = 0;
	std::vector< uint8_t > out;
	if ( ! ppBuffer || ! pnLength || ! Encode( *this, pszType, nQuality, out ) || out.empty() )
		return FALSE;
	*ppBuffer = new BYTE[ out.size() ];
	memcpy( *ppBuffer, out.data(), out.size() );
	*pnLength = (DWORD)out.size();
	return TRUE;
}

// The format follows the file's extension.
BOOL CImageFile::SaveToFile(LPCTSTR pszFile, int nQuality, DWORD* pnLength)
{
	if ( pnLength ) *pnLength = 0;
	std::vector< uint8_t > out;
	if ( ! pszFile || ! Encode( *this, pszFile, nQuality, out ) )
		return FALSE;
	std::ofstream file( compat::ToNativePath( pszFile ), std::ios::binary | std::ios::trunc );
	if ( ! file.write( reinterpret_cast< const char* >( out.data() ), out.size() ) )
		return FALSE;
	file.close();
	if ( ! file )
		return FALSE;
	if ( pnLength ) *pnLength = (DWORD)out.size();
	return TRUE;
}

DWORD CImageFile::GetSerialSize() const
{
	if ( ! IsLoaded() ) return 4;
	return 12 + ( ( m_nWidth * m_nComponents + 3 ) & ~3 ) * m_nHeight;
}

// Same layout as ImageFile.cpp on Windows.
void CImageFile::Serialize(CArchive& ar)
{
	if ( ar.IsStoring() )
	{
		if ( ! IsLoaded() )
		{
			ar << (int)0;
			return;
		}
		ar << m_nWidth;
		ar << m_nHeight;
		const DWORD nCompositeValue = ( (DWORD)m_nFlags << 16 ) | m_nComponents;
		ar << nCompositeValue;
		ar.Write( m_pImage, ( ( m_nWidth * m_nComponents + 3 ) & ~3 ) * m_nHeight );
	}
	else
	{
		Clear();
		ar >> m_nWidth;
		if ( ! m_nWidth )
			return;
		ar >> m_nHeight;
		DWORD nCompositeValue;
		ar >> nCompositeValue;
		m_nComponents = nCompositeValue & 0x0000FFFF;
		m_nFlags = (WORD)( nCompositeValue >> 16 );
		const int nPitch = ( m_nWidth * m_nComponents + 3 ) & ~3;
		m_pImage = new BYTE[ nPitch * m_nHeight ];
		ReadArchive( ar, m_pImage, nPitch * m_nHeight );
		m_bScanned = TRUE;
	}
}

/////////////////////////////////////////////////////////////////////////////
// CImageFile image modification (Windows' code)

BOOL CImageFile::FitTo(int nNewWidth, int nNewHeight)
{
	if ( m_nWidth <= 0 || m_nHeight <= 0 )
		return FALSE;

	int nSize = ( nNewHeight * m_nWidth ) / m_nHeight;
	if ( nSize > nNewWidth )
	{
		nSize = ( nNewWidth * m_nHeight ) / m_nWidth;
		return Resample( nNewWidth, max( nSize, 1 ) );
	}
	else
	{
		return Resample( max( nSize, 1 ), nNewHeight );
	}
}

BOOL CImageFile::Resample(int nNewWidth, int nNewHeight)
{
	if ( m_nWidth <= 0 || m_nHeight <= 0 )
		return FALSE;
	if ( nNewWidth <= 0 || nNewHeight <= 0 )
		return FALSE;
	if ( ! IsLoaded() )
		return FALSE;
	if ( m_nComponents != 3 )
		return FALSE;
	if ( nNewWidth == m_nWidth && nNewHeight == m_nHeight )
		return TRUE;

	DWORD nInPitch	= ( m_nWidth * 3 + 3 ) & ~3u;
	DWORD nOutPitch	= ( nNewWidth * 3 + 3 ) & ~3u;

	BYTE* pNew = new BYTE[ nOutPitch * nNewHeight ];
	BYTE* pOut = pNew;

	int* pColInfo = new int[ nNewWidth * 2 ];
	int* pColPtr = pColInfo;

	for ( int nX = 0 ; nX < nNewWidth ; nX++ )
	{
		int nFirst = ( nX * m_nWidth / nNewWidth );
		int nCount = ( (nX+1) * m_nWidth / nNewWidth ) - nFirst + 1;
		if ( nFirst + nCount >= m_nWidth ) nCount = 1;
		*pColPtr++ = nFirst * 3;
		*pColPtr++ = nCount;
	}

	for ( int nY = 0 ; nY < nNewHeight ; nY++ )
	{
		int nFirst = ( nY * m_nHeight / nNewHeight );
		int nCount = ( ( nY + 1 ) * m_nHeight / nNewHeight ) - nFirst + 1;

		if ( nFirst + nCount >= m_nHeight ) nCount = 1;

		BYTE* pRow = m_pImage + nInPitch * nFirst;
		pColPtr = pColInfo;

		for ( int nX = 0 ; nX < nNewWidth ; nX++, pColPtr++ )
		{
			BYTE* pIn = pRow + *pColPtr++;

			DWORD nRed = 0, nGreen = 0, nBlue = 0, nPixels = 0;

			for ( int nYY = nCount ; nYY ; nYY-- )
			{
				for ( int nXX = *pColPtr ; nXX ; nXX-- )
				{
					nRed	+= *pIn++;
					nGreen	+= *pIn++;
					nBlue	+= *pIn++;
					nPixels++;
				}

				pIn += nInPitch - *pColPtr - *pColPtr - *pColPtr;
			}

			*pOut++ = (BYTE)( nRed / nPixels );
			*pOut++ = (BYTE)( nGreen / nPixels );
			*pOut++ = (BYTE)( nBlue / nPixels );

		}
		pOut += ( nOutPitch - nNewWidth * 3 );
	}

	delete [] pColInfo;
	delete [] m_pImage;

	m_pImage	= pNew;
	m_nWidth	= nNewWidth;
	m_nHeight	= nNewHeight;

	return TRUE;
}

BOOL CImageFile::EnsureRGB(COLORREF crBack)
{
	if ( ! IsLoaded() || m_nWidth <= 0 || m_nHeight <= 0 )
		return FALSE;
	else if ( m_nComponents == 3 )
		return TRUE;
	else if ( m_nComponents == 1 )
		return MonoToRGB();
	else if ( m_nComponents == 4 )
		return AlphaToRGB( crBack );
	else
		return FALSE;
}

BOOL CImageFile::MonoToRGB()
{
	if ( ! IsLoaded() ) return FALSE;
	if ( m_nComponents == 3 ) return TRUE;
	if ( m_nComponents != 1 ) return FALSE;

	DWORD nInPitch	= ( m_nWidth + 3 ) & ~3u;
	DWORD nOutPitch	= ( m_nWidth * 3 + 3 ) & ~3u;

	BYTE* pNew		= new BYTE[ nOutPitch * m_nHeight ];
	BYTE* pInRow	= m_pImage;
	BYTE* pOutRow	= pNew;

	for ( int nY = m_nHeight ; nY ; nY-- )
	{
		BYTE* pInCol	= pInRow;
		BYTE* pOutCol	= pOutRow;

		for ( int nX = m_nWidth ; nX ; nX-- )
		{
			*pOutCol++ = *pInCol;
			*pOutCol++ = *pInCol;
			*pOutCol++ = *pInCol++;
		}

		pInRow += nInPitch;
		pOutRow += nOutPitch;
	}

	delete [] m_pImage;

	m_pImage		= pNew;
	m_nComponents	= 3;

	return TRUE;
}

BOOL CImageFile::AlphaToRGB(COLORREF crBack)
{
	if ( ! IsLoaded() ) return FALSE;
	if ( m_nComponents == 3 ) return TRUE;
	if ( m_nComponents != 4 ) return FALSE;

	DWORD nInPitch	= ( m_nWidth * 4 + 3 ) & ~3u;
	DWORD nOutPitch	= ( m_nWidth * 3 + 3 ) & ~3u;

	BYTE* pNew		= new BYTE[ nOutPitch * m_nHeight ];
	BYTE* pInRow	= m_pImage;
	BYTE* pOutRow	= pNew;

	for ( int nY = m_nHeight ; nY ; nY-- )
	{
		BYTE* pInCol	= pInRow;
		BYTE* pOutCol	= pOutRow;

		for ( int nX = m_nWidth ; nX ; nX-- )
		{
			DWORD nAlpha = (DWORD)pInCol[3];

			if ( nAlpha == 255 )
			{
				*pOutCol++ = *pInCol++;
				*pOutCol++ = *pInCol++;
				*pOutCol++ = *pInCol++;
				pInCol++;
			}
			else if ( nAlpha == 0 )
			{
				*pOutCol++ = GetRValue( crBack );
				*pOutCol++ = GetGValue( crBack );
				*pOutCol++ = GetBValue( crBack );
				pInCol += 4;
			}
			else
			{
				*pOutCol++ = (BYTE)( ( (DWORD)(*pInCol++) * nAlpha + (DWORD)GetRValue( crBack ) * ( 255 - nAlpha ) ) / 255 );
				*pOutCol++ = (BYTE)( ( (DWORD)(*pInCol++) * nAlpha + (DWORD)GetGValue( crBack ) * ( 255 - nAlpha ) ) / 255 );
				*pOutCol++ = (BYTE)( ( (DWORD)(*pInCol++) * nAlpha + (DWORD)GetBValue( crBack ) * ( 255 - nAlpha ) ) / 255 );
				pInCol++;
			}
		}

		pInRow += nInPitch;
		pOutRow += nOutPitch;
	}

	delete [] m_pImage;

	m_pImage		= pNew;
	m_nComponents	= 3;

	return TRUE;
}

BOOL CImageFile::SwapRGB()
{
	if ( ! IsLoaded() ) return FALSE;
	if ( m_nComponents != 3 && m_nComponents != 4 ) return FALSE;

	const DWORD nPitch = ( m_nWidth * m_nComponents + 3 ) & ~3u;
	BYTE* pImage = m_pImage;

	for ( int nY = m_nHeight ; nY ; nY-- )
	{
		BYTE* pRow = pImage;
		pImage += nPitch;

		for ( int nX = m_nWidth ; nX ; nX-- )
		{
			const BYTE nTemp = pRow[0];
			pRow[0] = pRow[2];
			pRow[2] = nTemp;
			pRow += m_nComponents;
		}
	}

	return TRUE;
}
