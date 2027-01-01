#ifndef __NAVBOT_RCNAV_LOGGING_H_
#define __NAVBOT_RCNAV_LOGGING_H_

#include <Recast.h>

class CRCLogger final : public rcContext
{
public:
	CRCLogger(const std::string_view prefix);
	~CRCLogger() final;

private:
	std::ofstream m_file;
	std::filesystem::path m_path;
	std::atomic_bool m_open; // did we try to open the file? so we don't spam error logs.
	std::mutex m_writemutex;

	void init(const std::string_view prefix);
	void doLog(const rcLogCategory category, const char* msg, const int len) final;
	void doResetLog() final;
	void openfile();

	static const char* getLogCategoryString(const rcLogCategory cat);
};


#endif // !__NAVBOT_RCNAV_LOGGING_H_
