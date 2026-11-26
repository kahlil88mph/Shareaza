//
// TlsPlatform.h (Linux engine host)
//
// On Windows the TLS code (TlsClient, TlsVerify, TlsPolicy and their callers
// in Connection and the HTTPS download) is written against Schannel and
// wincrypt: a session status is a SECURITY_STATUS, a peer certificate a
// PCCERT_CONTEXT, and certificate problems are the Windows error codes. This
// header gives Linux the same names, so that code compiles unchanged and the
// code that maps a status to a certificate problem (ProblemFromStatus) is
// shared. TlsLinux.cpp implements them over OpenSSL and maps its errors to
// these codes.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include <windows.h>
#include <compat/handles.h>	// files and SRW locks (TlsVerify builds without StdAfx.h)
#include <compat/afxfile.h>	// MoveFileEx, DeleteFile

typedef LONG SECURITY_STATUS;
typedef WCHAR SEC_WCHAR;

// A peer certificate and the chain the server sent (OpenSSL objects,
// reference counted; defined in TlsLinux.cpp).
struct CTlsCertificate;
typedef const CTlsCertificate* PCCERT_CONTEXT;
PCCERT_CONTEXT CertDuplicateCertificateContext(PCCERT_CONTEXT pCert);
BOOL CertFreeCertificateContext(PCCERT_CONTEXT pCert);

// Session status codes (winerror.h)
#define SEC_E_OK                       ((SECURITY_STATUS)0x00000000L)
#define SEC_E_INVALID_HANDLE           ((SECURITY_STATUS)0x80090301L)
#define SEC_E_UNSUPPORTED_FUNCTION     ((SECURITY_STATUS)0x80090302L)
#define SEC_E_INTERNAL_ERROR           ((SECURITY_STATUS)0x80090304L)
#define SEC_E_NO_CREDENTIALS           ((SECURITY_STATUS)0x8009030EL)
#define SEC_E_INCOMPLETE_MESSAGE       ((SECURITY_STATUS)0x80090318L)
#define SEC_E_ILLEGAL_MESSAGE          ((SECURITY_STATUS)0x80090326L)
#define SEC_E_DECRYPT_FAILURE          ((SECURITY_STATUS)0x80090330L)
#define SEC_E_ALGORITHM_MISMATCH       ((SECURITY_STATUS)0x80090331L)
#define SEC_E_INVALID_PARAMETER        ((SECURITY_STATUS)0x8009035DL)
#define SEC_I_CONTINUE_NEEDED          ((SECURITY_STATUS)0x00090312L)
#define SEC_I_CONTEXT_EXPIRED          ((SECURITY_STATUS)0x00090317L)
#define SEC_E_WRONG_PRINCIPAL          ((SECURITY_STATUS)0x80090322L)
#define SEC_E_UNTRUSTED_ROOT           ((SECURITY_STATUS)0x80090325L)
#define SEC_E_CERT_UNKNOWN             ((SECURITY_STATUS)0x80090327L)
#define SEC_E_CERT_EXPIRED             ((SECURITY_STATUS)0x80090328L)
#define SEC_E_CERT_WRONG_USAGE         ((SECURITY_STATUS)0x80090349L)
#define SEC_E_ISSUING_CA_UNTRUSTED     ((SECURITY_STATUS)0x80090352L)

// Certificate chain problems (winerror.h)
#define CERT_E_EXPIRED                 ((HRESULT)0x800B0101L)
#define CERT_E_VALIDITYPERIODNESTING   ((HRESULT)0x800B0102L)
#define CERT_E_ROLE                    ((HRESULT)0x800B0103L)
#define CERT_E_PATHLENCONST            ((HRESULT)0x800B0104L)
#define CERT_E_CRITICAL                ((HRESULT)0x800B0105L)
#define CERT_E_PURPOSE                 ((HRESULT)0x800B0106L)
#define CERT_E_ISSUERCHAINING          ((HRESULT)0x800B0107L)
#define CERT_E_MALFORMED               ((HRESULT)0x800B0108L)
#define CERT_E_UNTRUSTEDROOT           ((HRESULT)0x800B0109L)
#define CERT_E_CHAINING                ((HRESULT)0x800B010AL)
#define CERT_E_REVOKED                 ((HRESULT)0x800B010CL)
#define CERT_E_UNTRUSTEDTESTROOT       ((HRESULT)0x800B010DL)
#define CERT_E_REVOCATION_FAILURE      ((HRESULT)0x800B010EL)
#define CERT_E_CN_NO_MATCH             ((HRESULT)0x800B010FL)
#define CERT_E_WRONG_USAGE             ((HRESULT)0x800B0110L)
#define TRUST_E_EXPLICIT_DISTRUST      ((HRESULT)0x800B0111L)
#define CERT_E_UNTRUSTEDCA             ((HRESULT)0x800B0112L)
#define CERT_E_INVALID_POLICY          ((HRESULT)0x800B0113L)
#define CERT_E_INVALID_NAME            ((HRESULT)0x800B0114L)
#define CRYPT_E_REVOKED                ((HRESULT)0x80092010L)
#define CRYPT_E_NO_REVOCATION_CHECK    ((HRESULT)0x80092012L)
#define CRYPT_E_REVOCATION_OFFLINE     ((HRESULT)0x80092013L)
#define TRUST_E_CERT_SIGNATURE         ((HRESULT)0x80096004L)
#define TRUST_E_BASIC_CONSTRAINTS      ((HRESULT)0x80096019L)

// Protocol versions (schannel.h), as CTlsClient::Protocol reports them
#define SP_PROT_TLS1_0_CLIENT 0x00000080
#define SP_PROT_TLS1_1_CLIENT 0x00000200
#define SP_PROT_TLS1_2_CLIENT 0x00000800
#define SP_PROT_TLS1_3_CLIENT 0x00002000
