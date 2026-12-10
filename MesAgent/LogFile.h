// LogFile.h : 헤더 파일
//
#pragma once

class CLogFile  
{
public:
	CLogFile();
	virtual ~CLogFile();

private:
	void Create_Folder(CString sPath);
	void Write_Log(LPCTSTR pszFolder, const CString& sLog);

public:
	// 통신 연결/끊김/오류, 예외, 크래시 등 중요 이벤트만 모아서 기록
	// LOG\Event\YYYYMMDD.txt
	void Save_EventLog(CString sLog);
	void Save_AgentLog(CString sLog);
	void Save_HandlerLog(CString sLog);
	void Save_HostLog(CString sLog);
};

extern CLogFile g_objLogFile;

///////////////////////////////////////////////////////////////////////////////
