///////////////////////////////////////////////////////////////////////////////
// CrashHandler.cpp
//
// 주의 : 크래시 처리 경로에서는 힙/MFC/CString 상태가 손상되었을 수 있으므로
//        Win32 API 와 고정 크기 버퍼만 사용함
//
#include "stdafx.h"
#include "CrashHandler.h"

#include <dbghelp.h>
#include <signal.h>
#include <eh.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef PROCESS_CALLBACK_FILTER_ENABLED
#define PROCESS_CALLBACK_FILTER_ENABLED	0x1
#endif

// 사용자 정의 예외 코드 (CRT 오류를 덤프로 남기기 위해 사용)
#define EXCODE_INVALID_PARAMETER	0xE0000001
#define EXCODE_PURE_CALL			0xE0000002
#define EXCODE_ABORT				0xE0000003
#define EXCODE_TERMINATE			0xE0000004
#define EXCODE_CPP					0xE06D7363	// MSVC C++ throw

namespace
{
	const int MAX_DUMP_FILES = 20;		// 보관할 덤프 파일 최대 개수 (오래된 것부터 삭제)

	typedef BOOL (WINAPI *PFN_MINIDUMPWRITEDUMP)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
		PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
	typedef BOOL (WINAPI *PFN_GETPOLICY)(LPDWORD);
	typedef BOOL (WINAPI *PFN_SETPOLICY)(DWORD);

	char g_szLogDir[MAX_PATH]		= { 0 };
	char g_szEventDir[MAX_PATH]		= { 0 };
	char g_szDumpDir[MAX_PATH]		= { 0 };
	char g_szRunningFile[MAX_PATH]	= { 0 };
	char g_szVersion[64]			= { 0 };

	BOOL g_bInstalled = FALSE;
	PFN_MINIDUMPWRITEDUMP g_pfnMiniDumpWriteDump = NULL;

	volatile LONG g_lCrashing = 0;		// 크래시 처리 중 (재진입 방지)
	volatile LONG g_lDumpBusy = 0;		// 덤프 작성 중

	// Hang 감시
	HANDLE	g_hHangThread = NULL;
	HANDLE	g_hHangStop = NULL;
	HWND	g_hWatchWnd = NULL;
	DWORD	g_dwHangMs = 60000;

	struct DUMP_PARAM {
		EXCEPTION_POINTERS*	pEx;
		DWORD				dwThreadId;
		const char*			pszReason;
		char				szPath[MAX_PATH];
		BOOL				bOk;
		DWORD				dwError;
	};
	DUMP_PARAM g_DumpParam;

	///////////////////////////////////////////////////////////////////////////
	// 크래시 안전 로그 (LOG\Event\YYYYMMDD.txt 에 추가)

	void Raw_EventLog(const char* pszText)
	{
		if (g_szEventDir[0] == 0) return;

		CreateDirectoryA(g_szLogDir, NULL);
		CreateDirectoryA(g_szEventDir, NULL);

		SYSTEMTIME t;
		GetLocalTime(&t);

		char szFile[MAX_PATH];
		_snprintf_s(szFile, _TRUNCATE, "%s\\%04d%02d%02d.txt", g_szEventDir, t.wYear, t.wMonth, t.wDay);

		char szLine[2048];
		int nLen = _snprintf_s(szLine, _TRUNCATE, "[%02d:%02d:%02d %03d] %s\r\n",
			t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, pszText);
		if (nLen < 0) nLen = (int)strlen(szLine);

		for (int nRetry = 0; nRetry < 10; nRetry++) {
			HANDLE hFile = CreateFileA(szFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
				NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
			if (hFile != INVALID_HANDLE_VALUE) {
				DWORD dwWritten = 0;
				WriteFile(hFile, szLine, (DWORD)nLen, &dwWritten, NULL);
				FlushFileBuffers(hFile);
				CloseHandle(hFile);
				return;
			}
			if (GetLastError() != ERROR_SHARING_VIOLATION) return;
			Sleep(20);
		}
	}

	const char* Get_ExceptionName(DWORD dwCode)
	{
		switch (dwCode) {
		case EXCEPTION_ACCESS_VIOLATION:		return "ACCESS_VIOLATION";
		case EXCEPTION_STACK_OVERFLOW:			return "STACK_OVERFLOW";
		case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:	return "ARRAY_BOUNDS_EXCEEDED";
		case EXCEPTION_DATATYPE_MISALIGNMENT:	return "DATATYPE_MISALIGNMENT";
		case EXCEPTION_FLT_DIVIDE_BY_ZERO:		return "FLT_DIVIDE_BY_ZERO";
		case EXCEPTION_INT_DIVIDE_BY_ZERO:		return "INT_DIVIDE_BY_ZERO";
		case EXCEPTION_ILLEGAL_INSTRUCTION:		return "ILLEGAL_INSTRUCTION";
		case EXCEPTION_IN_PAGE_ERROR:			return "IN_PAGE_ERROR";
		case EXCEPTION_PRIV_INSTRUCTION:		return "PRIV_INSTRUCTION";
		case EXCEPTION_NONCONTINUABLE_EXCEPTION:return "NONCONTINUABLE_EXCEPTION";
		case 0xC0000374:						return "HEAP_CORRUPTION";
		case 0xC0000409:						return "STACK_BUFFER_OVERRUN";
		case EXCODE_CPP:						return "CPP_EXCEPTION";
		case EXCODE_INVALID_PARAMETER:			return "CRT_INVALID_PARAMETER";
		case EXCODE_PURE_CALL:					return "CRT_PURE_VIRTUAL_CALL";
		case EXCODE_ABORT:						return "CRT_ABORT";
		case EXCODE_TERMINATE:					return "CRT_TERMINATE";
		default:								return "UNKNOWN";
		}
	}

	// 주소 -> "모듈명+오프셋"
	void Describe_Address(const void* pAddr, char* pszOut, size_t nOut)
	{
		HMODULE hMod = NULL;
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				(LPCSTR)pAddr, &hMod) && hMod != NULL) {
			char szPath[MAX_PATH] = { 0 };
			GetModuleFileNameA(hMod, szPath, MAX_PATH);
			const char* pszName = strrchr(szPath, '\\');
			pszName = pszName ? pszName + 1 : szPath;
			_snprintf_s(pszOut, nOut, _TRUNCATE, "%s+0x%IX (0x%p)", pszName,
				(ULONG_PTR)pAddr - (ULONG_PTR)hMod, pAddr);
		} else {
			_snprintf_s(pszOut, nOut, _TRUNCATE, "0x%p", pAddr);
		}
	}

	///////////////////////////////////////////////////////////////////////////
	// 덤프 작성

	DWORD WINAPI Dump_Thread(LPVOID pParam)
	{
		DUMP_PARAM* pDump = (DUMP_PARAM*)pParam;
		pDump->bOk = FALSE;
		pDump->dwError = 0;

		if (g_pfnMiniDumpWriteDump == NULL) { pDump->dwError = ERROR_PROC_NOT_FOUND; return 0; }

		CreateDirectoryA(g_szDumpDir, NULL);

		SYSTEMTIME t;
		GetLocalTime(&t);
		// 파일명은 날짜로 시작 (정렬 = 시간순)
		_snprintf_s(pDump->szPath, _TRUNCATE, "%s\\%04d%02d%02d_%02d%02d%02d_%s.dmp", g_szDumpDir,
			t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, pDump->pszReason);

		HANDLE hFile = CreateFileA(pDump->szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hFile == INVALID_HANDLE_VALUE) { pDump->dwError = GetLastError(); return 0; }

		MINIDUMP_EXCEPTION_INFORMATION mei;
		mei.ThreadId = pDump->dwThreadId;
		mei.ExceptionPointers = pDump->pEx;
		mei.ClientPointers = FALSE;
		PMINIDUMP_EXCEPTION_INFORMATION pMei = pDump->pEx ? &mei : NULL;

		// 스택 + 전역변수 + 참조 메모리 + 핸들 정보 (보통 수 MB)
		MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithDataSegs | MiniDumpWithHandleData |
			MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);

		BOOL bOk = g_pfnMiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, type, pMei, NULL, NULL);
		if (!bOk) {
			// 구버전 dbghelp 는 일부 옵션을 지원하지 않음 -> 기본 옵션으로 재시도
			SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
			SetEndOfFile(hFile);
			bOk = g_pfnMiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile,
				(MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithDataSegs), pMei, NULL, NULL);
		}
		if (!bOk) pDump->dwError = GetLastError();
		CloseHandle(hFile);

		if (!bOk) DeleteFileA(pDump->szPath);
		pDump->bOk = bOk;
		return 0;
	}

	// 별도 스레드에서 덤프 작성 (Stack Overflow 상태에서도 동작하도록)
	BOOL Write_Dump(const char* pszReason, EXCEPTION_POINTERS* pEx, char* pszPathOut, size_t nPathOut, DWORD* pdwError)
	{
		// 다른 덤프 작성 중이면 최대 30초 대기
		for (int i = 0; InterlockedCompareExchange(&g_lDumpBusy, 1, 0) != 0; i++) {
			if (i >= 300) { if (pdwError) *pdwError = ERROR_BUSY; return FALSE; }
			Sleep(100);
		}

		memset(&g_DumpParam, 0, sizeof(g_DumpParam));
		g_DumpParam.pEx = pEx;
		g_DumpParam.dwThreadId = GetCurrentThreadId();
		g_DumpParam.pszReason = pszReason;

		HANDLE hThread = CreateThread(NULL, 0, Dump_Thread, &g_DumpParam, 0, NULL);
		if (hThread != NULL) {
			if (WaitForSingleObject(hThread, 180000) == WAIT_TIMEOUT) {
				CloseHandle(hThread);
				if (pdwError) *pdwError = WAIT_TIMEOUT;
				return FALSE;	// g_lDumpBusy 는 해제하지 않음 (스레드가 아직 g_DumpParam 사용 중)
			}
			CloseHandle(hThread);
		} else {
			Dump_Thread(&g_DumpParam);
		}

		BOOL bOk = g_DumpParam.bOk;
		if (pszPathOut) strncpy_s(pszPathOut, nPathOut, g_DumpParam.szPath, _TRUNCATE);
		if (pdwError) *pdwError = g_DumpParam.dwError;

		InterlockedExchange(&g_lDumpBusy, 0);
		return bOk;
	}

	///////////////////////////////////////////////////////////////////////////
	// 치명적 오류 처리 : 로그 + 덤프

	void Report_Fatal(const char* pszReason, EXCEPTION_POINTERS* pEx, const char* pszDetail)
	{
		char szLine[1024];
		char szWhere[MAX_PATH + 64] = "unknown";
		DWORD dwCode = 0;

		if (pEx && pEx->ExceptionRecord) {
			dwCode = pEx->ExceptionRecord->ExceptionCode;
			Describe_Address(pEx->ExceptionRecord->ExceptionAddress, szWhere, sizeof(szWhere));
		}

		_snprintf_s(szLine, _TRUNCATE, "[CRASH] %s : code=0x%08lX(%s), address=%s, thread=%lu, version=%s",
			pszReason, dwCode, Get_ExceptionName(dwCode), szWhere, GetCurrentThreadId(), g_szVersion);
		Raw_EventLog(szLine);

		if (dwCode == EXCEPTION_ACCESS_VIOLATION && pEx->ExceptionRecord->NumberParameters >= 2) {
			ULONG_PTR nOp = pEx->ExceptionRecord->ExceptionInformation[0];
			_snprintf_s(szLine, _TRUNCATE, "[CRASH] Access violation %s address 0x%p",
				nOp == 0 ? "reading" : (nOp == 1 ? "writing" : "executing"),
				(void*)pEx->ExceptionRecord->ExceptionInformation[1]);
			Raw_EventLog(szLine);
		}
		if (pszDetail && pszDetail[0]) {
			_snprintf_s(szLine, _TRUNCATE, "[CRASH] Detail : %s", pszDetail);
			Raw_EventLog(szLine);
		}

		char szDump[MAX_PATH] = { 0 };
		DWORD dwError = 0;
		if (Write_Dump(pszReason, pEx, szDump, sizeof(szDump), &dwError)) {
			_snprintf_s(szLine, _TRUNCATE, "[CRASH] Dump saved : %s", szDump);
		} else {
			_snprintf_s(szLine, _TRUNCATE, "[CRASH] Dump failed : error=%lu", dwError);
		}
		Raw_EventLog(szLine);
		Raw_EventLog("[CRASH] Process terminated.");
	}

	LONG WINAPI Unhandled_Filter(EXCEPTION_POINTERS* pEx)
	{
		if (InterlockedExchange(&g_lCrashing, 1) == 0) {
			Report_Fatal("Crash", pEx, NULL);
		}
		// 프로세스 종료 (Windows 오류 대화상자로 멈추지 않도록)
		TerminateProcess(GetCurrentProcess(), pEx && pEx->ExceptionRecord ? pEx->ExceptionRecord->ExceptionCode : 1);
		return EXCEPTION_EXECUTE_HANDLER;
	}

	// 예외 정보(레지스터/스택)를 얻기 위해 예외를 발생시켜 처리
	// (C++ 객체를 사용하지 않는 함수여야 __try 사용 가능)
	void Fatal_WithContext(const char* pszReason, DWORD dwCode, const char* pszDetail)
	{
		if (InterlockedExchange(&g_lCrashing, 1) == 0) {
			__try {
				RaiseException(dwCode, EXCEPTION_NONCONTINUABLE, 0, NULL);
			} __except (Report_Fatal(pszReason, GetExceptionInformation(), pszDetail), EXCEPTION_EXECUTE_HANDLER) {
			}
		}
		TerminateProcess(GetCurrentProcess(), dwCode);
	}

	void __cdecl On_InvalidParameter(const wchar_t* pszExpr, const wchar_t* pszFunc, const wchar_t* pszFile,
		unsigned int nLine, uintptr_t)
	{
		// Release 빌드에서는 인자가 모두 NULL
		char szDetail[512] = { 0 };
		if (pszFunc || pszFile) {
			char szFunc[128] = { 0 }, szFile[256] = { 0 }, szExpr[128] = { 0 };
			if (pszFunc) WideCharToMultiByte(CP_ACP, 0, pszFunc, -1, szFunc, sizeof(szFunc) - 1, NULL, NULL);
			if (pszFile) WideCharToMultiByte(CP_ACP, 0, pszFile, -1, szFile, sizeof(szFile) - 1, NULL, NULL);
			if (pszExpr) WideCharToMultiByte(CP_ACP, 0, pszExpr, -1, szExpr, sizeof(szExpr) - 1, NULL, NULL);
			_snprintf_s(szDetail, _TRUNCATE, "func=%s, file=%s(%u), expr=%s", szFunc, szFile, nLine, szExpr);
		}
		Fatal_WithContext("InvalidParameter", EXCODE_INVALID_PARAMETER, szDetail);
	}

	void __cdecl On_PureCall()
	{
		Fatal_WithContext("PureCall", EXCODE_PURE_CALL, NULL);
	}

	void __cdecl On_Terminate()
	{
		Fatal_WithContext("Terminate", EXCODE_TERMINATE, NULL);
	}

	void __cdecl On_Abort(int)
	{
		Fatal_WithContext("Abort", EXCODE_ABORT, NULL);
	}

	///////////////////////////////////////////////////////////////////////////
	// 덤프 파일 정리 : 최근 MAX_DUMP_FILES 개만 보관

	void Cleanup_Dumps()
	{
		CString strFind;
		strFind.Format("%s\\*.dmp", g_szDumpDir);

		CStringArray arrFiles;
		CFileFind finder;
		BOOL bContinue = finder.FindFile(strFind);
		while (bContinue) {
			bContinue = finder.FindNextFile();
			if (!finder.IsDirectory()) arrFiles.Add(finder.GetFileName());
		}
		finder.Close();

		if (arrFiles.GetSize() <= MAX_DUMP_FILES) return;

		// 이름순(= 시간순) 정렬
		for (INT_PTR i = 1; i < arrFiles.GetSize(); i++) {
			CString strKey = arrFiles[i];
			INT_PTR j = i - 1;
			while (j >= 0 && arrFiles[j].CompareNoCase(strKey) > 0) { arrFiles[j + 1] = arrFiles[j]; j--; }
			arrFiles[j + 1] = strKey;
		}

		INT_PTR nDelete = arrFiles.GetSize() - MAX_DUMP_FILES;
		for (INT_PTR i = 0; i < nDelete; i++) {
			CString strPath;
			strPath.Format("%s\\%s", g_szDumpDir, arrFiles[i]);
			DeleteFile(strPath);
		}
	}

	///////////////////////////////////////////////////////////////////////////
	// 응답 없음(Hang) 감시 스레드

	DWORD WINAPI Hang_Thread(LPVOID)
	{
		DWORD dwHungSince = 0;
		BOOL bReported = FALSE;
		char szLine[512];

		while (WaitForSingleObject(g_hHangStop, 5000) == WAIT_TIMEOUT) {
			HWND hWnd = g_hWatchWnd;
			if (hWnd == NULL || !IsWindow(hWnd)) continue;
			if (IsDebuggerPresent()) { dwHungSince = 0; continue; }	// 디버깅 중 중단점은 무시

			DWORD_PTR dwResult = 0;
			BOOL bResponding = SendMessageTimeoutA(hWnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &dwResult) != 0;
			if (WaitForSingleObject(g_hHangStop, 0) == WAIT_OBJECT_0) break;

			DWORD dwNow = GetTickCount();
			if (bResponding) {
				if (bReported) {
					_snprintf_s(szLine, _TRUNCATE, "[HANG] Main window responding again (not responding for about %lu sec).",
						(dwNow - dwHungSince) / 1000);
					Raw_EventLog(szLine);
				}
				dwHungSince = 0;
				bReported = FALSE;
				continue;
			}

			if (dwHungSince == 0) {
				dwHungSince = dwNow;
				continue;
			}

			if (!bReported && dwNow - dwHungSince >= g_dwHangMs) {
				bReported = TRUE;
				_snprintf_s(szLine, _TRUNCATE, "[HANG] Main window not responding for %lu sec. Writing dump (program keeps running).",
					(dwNow - dwHungSince) / 1000);
				Raw_EventLog(szLine);

				char szDump[MAX_PATH] = { 0 };
				DWORD dwError = 0;
				if (Write_Dump("Hang", NULL, szDump, sizeof(szDump), &dwError))
					_snprintf_s(szLine, _TRUNCATE, "[HANG] Dump saved : %s", szDump);
				else
					_snprintf_s(szLine, _TRUNCATE, "[HANG] Dump failed : error=%lu", dwError);
				Raw_EventLog(szLine);
			}
		}
		return 0;
	}

	void Disable_CallbackExceptionFilter()
	{
		// 64bit Windows 에서 32bit 프로그램은 윈도우 메시지 처리 중 발생한 예외가
		// 조용히 무시되는 경우가 있음 -> 무시하지 않고 Unhandled_Filter 로 오도록 설정
		HMODULE hKernel = GetModuleHandleA("kernel32.dll");
		if (hKernel == NULL) return;
		PFN_GETPOLICY pfnGet = (PFN_GETPOLICY)GetProcAddress(hKernel, "GetProcessUserModeExceptionPolicy");
		PFN_SETPOLICY pfnSet = (PFN_SETPOLICY)GetProcAddress(hKernel, "SetProcessUserModeExceptionPolicy");
		DWORD dwFlags = 0;
		if (pfnGet && pfnSet && pfnGet(&dwFlags)) pfnSet(dwFlags & ~PROCESS_CALLBACK_FILTER_ENABLED);
	}
}

///////////////////////////////////////////////////////////////////////////////

void CrashHandler::Install(LPCTSTR pszBaseDir, LPCTSTR pszVersion)
{
	if (g_bInstalled) return;

	_snprintf_s(g_szLogDir, _TRUNCATE, "%s\\LOG", pszBaseDir);
	_snprintf_s(g_szEventDir, _TRUNCATE, "%s\\LOG\\Event", pszBaseDir);
	_snprintf_s(g_szDumpDir, _TRUNCATE, "%s\\Dump", pszBaseDir);
	_snprintf_s(g_szRunningFile, _TRUNCATE, "%s\\LOG\\MesAgent.running", pszBaseDir);
	strncpy_s(g_szVersion, pszVersion, _TRUNCATE);

	// dbghelp 는 크래시 시점이 아니라 미리 로드
	HMODULE hDbgHelp = LoadLibraryA("dbghelp.dll");
	if (hDbgHelp) g_pfnMiniDumpWriteDump = (PFN_MINIDUMPWRITEDUMP)GetProcAddress(hDbgHelp, "MiniDumpWriteDump");

	SetUnhandledExceptionFilter(Unhandled_Filter);
	_set_invalid_parameter_handler(On_InvalidParameter);
	_set_purecall_handler(On_PureCall);
	set_terminate(On_Terminate);
	signal(SIGABRT, On_Abort);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	Disable_CallbackExceptionFilter();

	char szLine[1024];
	char szExe[MAX_PATH] = { 0 };
	GetModuleFileNameA(NULL, szExe, MAX_PATH);

	// 이전 실행의 정상 종료 여부 확인
	CreateDirectoryA(g_szLogDir, NULL);
	HANDLE hPrev = CreateFileA(g_szRunningFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hPrev != INVALID_HANDLE_VALUE) {
		char szPrev[256] = { 0 };
		DWORD dwRead = 0;
		ReadFile(hPrev, szPrev, sizeof(szPrev) - 1, &dwRead, NULL);
		CloseHandle(hPrev);
		for (DWORD i = 0; i < dwRead; i++) if (szPrev[i] == '\r' || szPrev[i] == '\n') szPrev[i] = ' ';
		_snprintf_s(szLine, _TRUNCATE,
			"[WARN] Previous run did not exit normally (crash, forced kill, power off, ...). Previous run : %s", szPrev);
		Raw_EventLog(szLine);
	}

	// 실행 중 표시 파일 작성
	SYSTEMTIME t;
	GetLocalTime(&t);
	HANDLE hRun = CreateFileA(g_szRunningFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hRun != INVALID_HANDLE_VALUE) {
		int nLen = _snprintf_s(szLine, _TRUNCATE, "start=%04d-%02d-%02d %02d:%02d:%02d, pid=%lu, version=%s",
			t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(), g_szVersion);
		DWORD dwWritten = 0;
		if (nLen > 0) WriteFile(hRun, szLine, (DWORD)nLen, &dwWritten, NULL);
		CloseHandle(hRun);
	}

	_snprintf_s(szLine, _TRUNCATE, "[START] Program begin : version=%s, pid=%lu, exe=%s, dump=%s",
		g_szVersion, GetCurrentProcessId(), szExe, g_pfnMiniDumpWriteDump ? "enabled" : "DISABLED(dbghelp.dll not found)");
	Raw_EventLog(szLine);

	Cleanup_Dumps();
	g_bInstalled = TRUE;
}

void CrashHandler::Uninstall()
{
	if (!g_bInstalled) return;
	Stop_HangWatch();
	DeleteFileA(g_szRunningFile);
	Raw_EventLog("[END] Program end (normal).");
	g_bInstalled = FALSE;
}

void CrashHandler::Start_HangWatch(HWND hMainWnd, DWORD dwHangMs)
{
	if (!g_bInstalled || g_hHangThread != NULL) return;

	g_hWatchWnd = hMainWnd;
	g_dwHangMs = dwHangMs;
	g_hHangStop = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (g_hHangStop == NULL) return;

	g_hHangThread = CreateThread(NULL, 0, Hang_Thread, NULL, 0, NULL);
	if (g_hHangThread == NULL) {
		CloseHandle(g_hHangStop);
		g_hHangStop = NULL;
	}
}

void CrashHandler::Stop_HangWatch()
{
	if (g_hHangThread == NULL) return;

	g_hWatchWnd = NULL;
	SetEvent(g_hHangStop);
	WaitForSingleObject(g_hHangThread, 10000);	// SendMessageTimeout(최대 5초) 대기 포함
	CloseHandle(g_hHangThread);
	CloseHandle(g_hHangStop);
	g_hHangThread = NULL;
	g_hHangStop = NULL;
}

BOOL CrashHandler::Write_DumpNow(LPCTSTR pszReason)
{
	char szLine[512];
	char szDump[MAX_PATH] = { 0 };
	DWORD dwError = 0;

	BOOL bOk = Write_Dump(pszReason, NULL, szDump, sizeof(szDump), &dwError);
	if (bOk) _snprintf_s(szLine, _TRUNCATE, "[DUMP] %s : saved %s", pszReason, szDump);
	else _snprintf_s(szLine, _TRUNCATE, "[DUMP] %s : failed, error=%lu", pszReason, dwError);
	Raw_EventLog(szLine);
	return bOk;
}
