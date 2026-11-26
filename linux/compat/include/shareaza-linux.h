//
// shareaza-linux.h (Linux compatibility layer)
//
// Stands in for the Windows SDK, MFC and ATL headers that shareaza/StdAfx.h
// includes on Windows.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include <windows.h>
#include <winsock2.h>
#include <intrin.h>
#include <compat/afxcore.h>
#include <compat/atlcoll.h>
#include <compat/com.h>
#include <compat/ole.h>
#include <compat/afxfile.h>
#include <compat/atlfile.h>
#include <compat/afxgui.h>

#include <cmath>
#include <tchar.h>

// MSVC's checked iterators: a plain pointer here (std::copy into an array).
namespace stdext {
	template < typename T >
	inline T* make_checked_array_iterator(T* p, size_t /*nSize*/, size_t nIndex = 0) { return p + nIndex; }
}
