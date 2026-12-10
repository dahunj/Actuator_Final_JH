// Common.cpp : 구현 파일입니다.
//
#include "stdafx.h"
#include "Common.h"
#include "LogFile.h"

#define DELETE_LOG_DAY	 180

// CCommon
CCommon g_objCommon;

IMPLEMENT_DYNAMIC(CCommon, CWnd)

CCommon::CCommon()
{
}

CCommon::~CCommon()
{
}

BEGIN_MESSAGE_MAP(CCommon, CWnd)
END_MESSAGE_MAP()

// CCommon 메시지 처리기입니다.

BOOL CCommon::Read_Config()
{
	CIniFileCS INI(gsCurrentDir + "\\Config.ini");
	if (!INI.Check_File()) { AfxMessageBox("Config.ini File Not Found!!!"); return FALSE; }

	gData.nHostPort = INI.Get_Integer("DATA", "HOST_PORT", 0);
	gData.sEquipId = INI.Get_String("DATA", "EQUIP_ID", "");
	gData.sErrFile = INI.Get_String("DATA", "ERROR_FILE", "");
	gData.bJahwa = INI.Get_Bool("DATA", "JAHWA", FALSE);

	return TRUE;
}

void CCommon::Delete_LogAll()
{
	// 로그는 LogFile.cpp 에서 <실행폴더>\LOG\<종류>\YYYYMMDD.txt 로 기록됨
	static LPCTSTR s_pszFolders[] = { "Agent", "Handler", "Host", "Event" };

	CString strLog, strDetail;
	int nTotal = 0;
	for (int i = 0; i < (int)_countof(s_pszFolders); i++) {
		int nDeleted = Delete_LogFile(gsCurrentDir + "\\LOG\\" + s_pszFolders[i]);
		if (nDeleted > 0) {
			strDetail.Format(" %s=%d", s_pszFolders[i], nDeleted);
			strLog += strDetail;
		}
		nTotal += nDeleted;
	}

	if (nTotal > 0) {
		strDetail.Format("[LOG] Deleted %d log files older than %d days :%s", nTotal, DELETE_LOG_DAY, strLog);
		g_objLogFile.Save_EventLog(strDetail);
		g_objLogFile.Save_AgentLog(strDetail);
	}
}

// 파일명이 YYYYMMDD 로 시작하고 DELETE_LOG_DAY 일보다 오래된 파일만 삭제. 삭제 개수 반환
// (날짜 형식이 아닌 파일은 삭제하지 않음)
int CCommon::Delete_LogFile(CString sPath)
{
	CString strFindPath, strFilePath, strFileName;
	strFindPath.Format("%s\\*.*", sPath);

	CFileFind Finder;
	BOOL bContinue = Finder.FindFile(strFindPath, NULL);

	CTime DelTime =  CTime::GetCurrentTime() - CTimeSpan(DELETE_LOG_DAY, 0, 0, 0);
	int nDeleted = 0;

	while (bContinue) {
		bContinue = Finder.FindNextFile();

		if (Finder.IsDots()) continue;
		if (Finder.IsDirectory()) continue;

		strFileName = Finder.GetFileName();
		if (strFileName.GetLength() < 8) continue;
		if (strFileName.Left(8).SpanIncluding("0123456789").GetLength() != 8) continue;

		int nYear = atoi(strFileName.Left(4));
		int nMonth = atoi(strFileName.Mid(4, 2));
		int nDay = atoi(strFileName.Mid(6, 2));
		if (nYear < 2000 || nYear > 2999 || nMonth < 1 || nMonth > 12 || nDay < 1 || nDay > 31) continue;

		CTime LogTime(nYear, nMonth, nDay, 0, 0, 0, 0);
		if (LogTime > DelTime) continue;

		strFilePath.Format("%s\\%s", sPath, strFileName);
		if (DeleteFile(strFilePath)) nDeleted++;
	}
	Finder.Close();

	return nDeleted;
}

void CCommon::DoEvents(int nSleep)
{
	MSG msg;
	if (PeekMessage(&msg, NULL, NULL, NULL, PM_REMOVE)) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	if (nSleep > 0) Sleep(nSleep);
}

///////////////////////////////////////////////////////////////////////////////
