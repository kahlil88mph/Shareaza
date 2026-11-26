//
// compat/handles.h (Linux compatibility layer)
//
// Waitable kernel objects: events and threads behind HANDLEs, with
// WaitForSingleObject / WaitForMultipleObjects semantics (auto-reset events
// are consumed by the waiter that wakes; WaitAll is atomic).
//
// All waitable state changes go through one process-wide mutex and condition
// variable. That keeps multi-object waits simple and correct; the engine has
// tens of threads, not thousands, so contention is not a concern.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include <type_traits>

#include <windows.h>
#include <atomic>
#include <functional>

#define WAIT_OBJECT_0    0x00000000u
#define WAIT_ABANDONED_0 0x00000080u
#define WAIT_TIMEOUT     0x00000102u
#define WAIT_FAILED      0xFFFFFFFFu
#define MAXIMUM_WAIT_OBJECTS 64
#define QS_ALLINPUT       0x04FFu
#define QS_ALLPOSTMESSAGE 0x0100u
#define MWMO_INPUTAVAILABLE 0x0004u
#define STILL_ACTIVE      259u
#define CREATE_SUSPENDED  0x00000004u
#define THREAD_PRIORITY_IDLE          (-15)
#define THREAD_PRIORITY_LOWEST        (-2)
#define THREAD_PRIORITY_BELOW_NORMAL  (-1)
#define THREAD_PRIORITY_NORMAL        0
#define THREAD_PRIORITY_ABOVE_NORMAL  1
#define THREAD_PRIORITY_HIGHEST       2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define DUPLICATE_SAME_ACCESS 0x00000002u

typedef LONG* PLONG;
typedef struct _SECURITY_ATTRIBUTES {
	DWORD  nLength;
	LPVOID lpSecurityDescriptor;
	BOOL   bInheritHandle;
} SECURITY_ATTRIBUTES, *PSECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;

namespace compat {

// Base of everything a HANDLE can refer to. Reference counted: CloseHandle
// drops one reference, and a running thread holds its own.
class KernelObject
{
public:
	KernelObject();
	virtual ~KernelObject();
	void AddRef() { ++m_nRef; }
	void Release() { if ( --m_nRef == 0 ) delete this; }
	// A reference, unless the last one is already gone (the object is being destroyed)
	bool TryAddRef()
	{
		int n = m_nRef.load();
		while ( n > 0 )
			if ( m_nRef.compare_exchange_weak( n, n + 1 ) )
				return true;
		return false;
	}
	// Called with the global wait lock held.
	virtual bool IsSignalled() const = 0;
	virtual void Acquire() {}	// a satisfied wait consumes the signal (auto-reset events)
private:
	std::atomic< int > m_nRef;
};

class EventObject : public KernelObject
{
public:
	EventObject(bool bManual, bool bInitial) : m_bManual( bManual ), m_bSignalled( bInitial ) {}
	bool IsSignalled() const override { return m_bSignalled; }
	void Acquire() override { if ( ! m_bManual ) m_bSignalled = false; }
	bool m_bManual;
	bool m_bSignalled;
};

class ThreadObject : public KernelObject
{
public:
	ThreadObject() : m_bExited( false ), m_nExitCode( STILL_ACTIVE ), m_nThreadID( 0 ) {}
	bool IsSignalled() const override { return m_bExited; }
	bool m_bExited;
	DWORD m_nExitCode;
	DWORD m_nThreadID;
};

void SetEventState(EventObject* p, bool bSignalled, bool bPulse = false);
KernelObject* FromHandle(HANDLE h);
// The object with a reference the caller releases: a wait keeps what it waits
// on alive while another thread closes the handle, as Windows does.
KernelObject* ReferenceHandle(HANDLE h);

// Start a thread running fn; returns its handle (released by CloseHandle).
HANDLE StartThread(std::function< DWORD() > fn, bool bSuspended, DWORD* pnThreadID);

} // namespace compat

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL bManualReset, BOOL bInitialState, LPCWSTR lpName);
#define CreateEvent CreateEventW
BOOL SetEvent(HANDLE hEvent);
BOOL ResetEvent(HANDLE hEvent);
BOOL PulseEvent(HANDLE hEvent);
BOOL CloseHandle(HANDLE hObject);
BOOL DuplicateHandle(HANDLE, HANDLE hSource, HANDLE, LPHANDLE lpTarget, DWORD, BOOL, DWORD);
HANDLE GetCurrentProcess();
DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
DWORD WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds);
// No window message queues on Linux: these wait on the handles only.
DWORD MsgWaitForMultipleObjects(DWORD nCount, const HANDLE* pHandles, BOOL bWaitAll, DWORD dwMilliseconds, DWORD dwWakeMask);
DWORD MsgWaitForMultipleObjectsEx(DWORD nCount, const HANDLE* pHandles, DWORD dwMilliseconds, DWORD dwWakeMask, DWORD dwFlags);
BOOL GetExitCodeThread(HANDLE hThread, LPDWORD lpExitCode);
DWORD ResumeThread(HANDLE hThread);
BOOL SetThreadPriority(HANDLE hThread, int nPriority);
int GetThreadPriority(HANDLE hThread);
BOOL SwitchToThread();
BOOL TerminateThread(HANDLE hThread, DWORD dwExitCode);
HANDLE GetCurrentThread();

// ---------------------------------------------------------------------------
// Files behind HANDLEs (CreateFile and friends), over POSIX descriptors.
// Synchronous only: OVERLAPPED is accepted and ignored except for its offset.

#define GENERIC_READ    0x80000000u
#define GENERIC_WRITE   0x40000000u
#define GENERIC_ALL     0x10000000u
#define FILE_SHARE_READ   0x00000001u
#define FILE_SHARE_WRITE  0x00000002u
#define FILE_SHARE_DELETE 0x00000004u
#define CREATE_NEW        1u
#define CREATE_ALWAYS     2u
#define OPEN_EXISTING     3u
#define OPEN_ALWAYS       4u
#define TRUNCATE_EXISTING 5u
#define FILE_FLAG_WRITE_THROUGH     0x80000000u
#define FILE_FLAG_OVERLAPPED        0x40000000u
#define FILE_FLAG_NO_BUFFERING      0x20000000u
#define FILE_FLAG_RANDOM_ACCESS     0x10000000u
#define FILE_FLAG_SEQUENTIAL_SCAN   0x08000000u
#define FILE_FLAG_DELETE_ON_CLOSE   0x04000000u
#define FILE_FLAG_BACKUP_SEMANTICS  0x02000000u
#define FILE_BEGIN   0u
#define FILE_CURRENT 1u
#define FILE_END     2u
#define INVALID_SET_FILE_POINTER 0xFFFFFFFFu
#define FSCTL_SET_SPARSE 0x000900C4u

typedef struct _OVERLAPPED {
	ULONG_PTR Internal, InternalHigh;
	union { struct { DWORD Offset; DWORD OffsetHigh; }; PVOID Pointer; };
	HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;

namespace compat {
class FileObject : public KernelObject
{
public:
	explicit FileObject(int fd) : m_fd( fd ) {}
	~FileObject() override;
	bool IsSignalled() const override { return true; }
	int m_fd;
};
// The descriptor behind a file HANDLE, or -1.
int FileDescriptor(HANDLE h);
}

HANDLE CreateFileW(LPCWSTR pszFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES,
	DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
#define CreateFile CreateFileW
// A UTF-8 name
HANDLE CreateFileA(LPCSTR pszFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES pSecurity,
	DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
BOOL ReadFile(HANDLE h, LPVOID pBuffer, DWORD nToRead, LPDWORD pnRead, LPOVERLAPPED pOverlapped);
BOOL WriteFile(HANDLE h, LPCVOID pBuffer, DWORD nToWrite, LPDWORD pnWritten, LPOVERLAPPED pOverlapped);
DWORD SetFilePointer(HANDLE h, LONG lDistance, PLONG plDistanceHigh, DWORD dwMoveMethod);
// Engine code casts the high part to long* (32-bit on Windows, 64-bit here).
// A template, so NULL still picks the PLONG version.
template < typename L, typename = typename std::enable_if< std::is_same< L, long >::value >::type >
inline DWORD SetFilePointer(HANDLE h, LONG lDistance, L* plDistanceHigh, DWORD dwMoveMethod)
{
	LONG nHigh = plDistanceHigh ? (LONG)*plDistanceHigh : 0;
	const DWORD r = SetFilePointer( h, lDistance, plDistanceHigh ? &nHigh : (PLONG)NULL, dwMoveMethod );
	if ( plDistanceHigh ) *plDistanceHigh = nHigh;
	return r;
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER liDistance, PLARGE_INTEGER pliNew, DWORD dwMoveMethod);
DWORD GetFileSize(HANDLE h, LPDWORD pnSizeHigh);
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER pSize);
BOOL SetEndOfFile(HANDLE h);
BOOL FlushFileBuffers(HANDLE h);
BOOL GetFileTime(HANDLE h, LPFILETIME pCreation, LPFILETIME pLastAccess, LPFILETIME pLastWrite);
BOOL SetFileTime(HANDLE h, const FILETIME* pCreation, const FILETIME* pLastAccess, const FILETIME* pLastWrite);
// Only FSCTL_SET_SPARSE, which is a no-op: Linux files are sparse already.
BOOL DeviceIoControl(HANDLE h, DWORD dwCode, LPVOID, DWORD, LPVOID, DWORD, LPDWORD pnReturned, LPOVERLAPPED);
LONG CompareFileTime(const FILETIME* a, const FILETIME* b);

// ---------------------------------------------------------------------------
// Folder change notifications over inotify. The handle is signalled when
// anything in the folder (and, with bWatchSubtree, below it) changes;
// FindNextChangeNotification re-arms it.

#define FILE_NOTIFY_CHANGE_FILE_NAME   0x00000001
#define FILE_NOTIFY_CHANGE_DIR_NAME    0x00000002
#define FILE_NOTIFY_CHANGE_ATTRIBUTES  0x00000004
#define FILE_NOTIFY_CHANGE_SIZE        0x00000008
#define FILE_NOTIFY_CHANGE_LAST_WRITE  0x00000010
#define FILE_NOTIFY_CHANGE_LAST_ACCESS 0x00000020
#define FILE_NOTIFY_CHANGE_CREATION    0x00000040
#define FILE_NOTIFY_CHANGE_SECURITY    0x00000100

HANDLE FindFirstChangeNotificationW(LPCWSTR pszPath, BOOL bWatchSubtree, DWORD dwFilter);
BOOL FindNextChangeNotification(HANDLE h);
BOOL FindCloseChangeNotification(HANDLE h);
#define FindFirstChangeNotification FindFirstChangeNotificationW

// ---------------------------------------------------------------------------
// Slim reader/writer locks over pthread rwlocks (no destroy needed: glibc's
// rwlock holds no resources).
typedef struct _SRWLOCK { pthread_rwlock_t l; } SRWLOCK, *PSRWLOCK;
#define SRWLOCK_INIT { PTHREAD_RWLOCK_INITIALIZER }
inline void InitializeSRWLock(PSRWLOCK p) { pthread_rwlock_init( &p->l, NULL ); }
inline void AcquireSRWLockShared(PSRWLOCK p) { pthread_rwlock_rdlock( &p->l ); }
inline void ReleaseSRWLockShared(PSRWLOCK p) { pthread_rwlock_unlock( &p->l ); }
inline void AcquireSRWLockExclusive(PSRWLOCK p) { pthread_rwlock_wrlock( &p->l ); }
inline void ReleaseSRWLockExclusive(PSRWLOCK p) { pthread_rwlock_unlock( &p->l ); }
inline BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK p) { return pthread_rwlock_trywrlock( &p->l ) == 0; }
inline BOOLEAN TryAcquireSRWLockShared(PSRWLOCK p) { return pthread_rwlock_tryrdlock( &p->l ) == 0; }
