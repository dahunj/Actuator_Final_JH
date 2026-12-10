// LogFile.cpp: implementation of the CLogFile class.
//
#include "stdafx.h"
#include "LogFile.h"

// CLogFile
CLogFile g_objLogFile;

CLogFile::CLogFile()
{
}

CLogFile::~CLogFile()
{
}

void CLogFile::Create_Folder(CString sPath)
{
	if (sPath == "") return;
	if (sPath.Right(1) == "\\") sPath = sPath.Left(sPath.GetLength() - 1);
	if (GetFileAttributes(sPath) != -1) return;	// Directory Exist!!!

	int nFound = sPath.ReverseFind('\\');
	Create_Folder(sPath.Left(nFound));

	CreateDirectory(sPath, NULL);
}

void CLogFile::Write_Log(LPCTSTR pszFolder, const CString& sLog)
{
	CString strPath = gsCurrentDir + "\\LOG\\" + pszFolder;

	Create_Folder(strPath);

	SYSTEMTIME time;
	GetLocalTime(&time);

	CString strFile, strSave;
	strFile.Format("%s\\%04d%02d%02d.txt", strPath, time.wYear, time.wMonth, time.wDay);

	CFile file;
	if (file.Open(strFile, CFile::modeCreate | CFile::modeNoTruncate | CFile::modeWrite | CFile::shareDenyNone)) {
		try {
			file.SeekToEnd();

			strSave.Format("[%02d:%02d:%02d %03d] %s\r\n", time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, sLog);

			file.Write(strSave, strSave.GetLength());
			file.Close();

		} catch (CFileException *pEx) {
			pEx->Delete();
		}
	}
}

void CLogFile::Save_EventLog(CString sLog)
{
	Write_Log("Event", sLog);
}

void CLogFile::Save_AgentLog(CString sLog)
{
	Write_Log("Agent", sLog);
}

void CLogFile::Save_HandlerLog(CString sLog)
{
	Write_Log("Handler", sLog);	// 항상 기록
}

void CLogFile::Save_HostLog(CString sLog)
{
	Write_Log("Host", sLog);	// 항상 기록
}

///////////////////////////////////////////////////////////////////////////////
