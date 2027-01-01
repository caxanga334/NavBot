#include NAVBOT_PCH_FILE
#include <mods/basemod.h>
#include <amtl/am-platform.h>
#include "rc_nav_logging.h"

CRCLogger::CRCLogger(const std::string_view prefix) :
	rcContext(true)
{
	init(prefix);
}

CRCLogger::~CRCLogger()
{
	if (m_file.is_open())
	{
		m_file.close();
	}
}

void CRCLogger::init(const std::string_view prefix)
{
	time_t time = smutils->GetAdjustedTime();
	std::tm local{};

#ifdef KE_CXX_MSVC
	localtime_s(&local, &time);   // MSVC: (tm*, const time_t*)
#else
	localtime_r(&time, &local);   // POSIX
#endif // KE_CXX_MSVC

	std::string mapname = extmanager->GetMod()->GetCurrentMapName(Mods::MapNameType::MAPNAME_UNIQUE);
    std::string filename = std::format("{}_{}_{:04}-{:02}-{:02}.log", prefix, mapname, local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
	std::array<char, PLATFORM_MAX_PATH> path;
	smutils->BuildPath(SourceMod::PathType::Path_SM, path.data(), path.size(), "logs/%s", filename.c_str());
	m_path.assign(path.data());
	m_open.store(false);
	// don't open the file here or we're going to create a log file for every map
}

void CRCLogger::doLog(const rcLogCategory category, const char* msg, const int len)
{
	openfile();
	std::lock_guard lock(m_writemutex);

	if (!m_file.is_open())
	{
		return; // open failed, do nothing
	}

	// recast's own buffer is 512
	std::array<char, 0x400> buffer;
	std::fill(buffer.begin(), buffer.end(), '\0');
	rcIgnoreUnused(len);
	m_file << "[" << getLogCategoryString(category) << "]: ";
	ke::SafeSprintf(buffer.data(), buffer.size(), "%s", msg);
	m_file << buffer.data();
	m_file << '\n';
}

void CRCLogger::doResetLog()
{
	std::lock_guard lock(m_writemutex);

	if (m_file.is_open())
	{
		m_file.close();
		m_open.store(false);
	}
}

void CRCLogger::openfile()
{
	if (m_open.load())
	{
		return;
	}

	m_file.open(m_path);
	m_open.store(true);
}

const char* CRCLogger::getLogCategoryString(const rcLogCategory cat)
{
	using namespace std::literals::string_view_literals;

	constexpr std::array names = {
		"PROGRESS"sv,
		"WARNING"sv,
		"ERROR"sv,
	};

	// rcLogCategory starts at 1
	return names.at(static_cast<std::size_t>(cat) - 1U).data();
}
