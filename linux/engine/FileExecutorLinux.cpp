//
// FileExecutorLinux.cpp (Linux engine host): opening files, and virus scans.
//
// On Windows the engine opens a finished download or a library file with
// the shell (CFileExecutor: the associated program, or the configured media
// player) and asks the installed anti-virus to scan new files (CAntiVirus,
// over AMSI). In the Linux build opening files is the interface's job: the
// engine opens nothing itself, and these calls report that nothing was run.
// There is no system-wide scanning interface like AMSI, so a new file counts
// as clean.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "AntiVirus.h"
#include "FileExecutor.h"

CAntiVirus AntiVirus;

bool CAntiVirus::Scan(LPCTSTR /*szPath*/)
{
	return true;
}

// Not run here, so not "safe to run here" either: previews of incomplete
// downloads are not started by the engine.
TRISTATE CFileExecutor::IsSafeExecute(LPCTSTR /*szExt*/, LPCTSTR /*szFile*/)
{
	return TRI_FALSE;
}

TRISTATE CFileExecutor::IsVerified(LPCTSTR /*szFile*/)
{
	return TRI_TRUE;
}

BOOL CFileExecutor::Execute(LPCTSTR pszFile, LPCTSTR /*pszExt*/)
{
	theApp.Message( MSG_DEBUG, _T("Not opening \"%s\": the interface opens files."), pszFile );
	return FALSE;
}

BOOL CFileExecutor::Execute(const CStringList& /*pList*/)
{
	return FALSE;
}

BOOL CFileExecutor::Enqueue(LPCTSTR pszFile, LPCTSTR /*pszExt*/)
{
	theApp.Message( MSG_DEBUG, _T("Not enqueuing \"%s\": the interface opens files."), pszFile );
	return FALSE;
}

BOOL CFileExecutor::Enqueue(const CStringList& /*pList*/)
{
	return FALSE;
}

BOOL CFileExecutor::DisplayURL(LPCTSTR /*pszURL*/)
{
	return FALSE;
}
