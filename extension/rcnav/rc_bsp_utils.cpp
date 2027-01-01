#include NAVBOT_PCH_FILE
#if SOURCE_ENGINE > SE_DARKMESSIAH
#include <tier1/lzmaDecoder.h>
#endif // SOURCE_ENGINE > SE_DARKMESSIAH
#include "rc_bsp_utils.h"

bool rcnav::bsp::IsLumpCompressed(std::span<const std::byte> file, const lump_t& lump)
{
#if SOURCE_ENGINE > SE_DARKMESSIAH
	const auto ofs = static_cast<std::size_t>(lump.fileofs);
	unsigned char* data = const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(file.data() + ofs));

#if SOURCE_ENGINE == SE_SDK2013 || SOURCE_ENGINE == SE_TF2 || SOURCE_ENGINE == SE_DODS
	return CLZMA::IsCompressed(data);
#else
	CLZMA lzma;
	return lzma.IsCompressed(data);
#endif // SOURCE_ENGINE == SE_SDK2013

#else
	// No LZMA in EP1
	return false;
#endif // SOURCE_ENGINE > SE_DARKMESSIAH
}

std::size_t rcnav::bsp::DecompressLump(std::span<const std::byte> file, const lump_t& lump, std::unique_ptr<std::byte[]>& out)
{
#if SOURCE_ENGINE > SE_DARKMESSIAH
	const auto ofs = static_cast<std::size_t>(lump.fileofs);
	unsigned char* data = const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(file.data() + ofs));
#if SOURCE_ENGINE == SE_SDK2013 || SOURCE_ENGINE == SE_TF2 || SOURCE_ENGINE == SE_DODS
	std::size_t size = static_cast<std::size_t>(CLZMA::GetActualSize(data));
#else
	CLZMA lzma;
	std::size_t size = static_cast<std::size_t>(lzma.GetActualSize(data));
#endif // SOURCE_ENGINE == SE_SDK2013
	
	if (size == 0)
	{
		return 0; // ???
	}

	out = std::make_unique<std::byte[]>(size);

#if SOURCE_ENGINE == SE_SDK2013 || SOURCE_ENGINE == SE_TF2 || SOURCE_ENGINE == SE_DODS
	return static_cast<std::size_t>(CLZMA::Uncompress(data, reinterpret_cast<unsigned char*>(out.get())));
#else
	return static_cast<std::size_t>(lzma.Uncompress(data, reinterpret_cast<unsigned char*>(out.get())));
#endif // SOURCE_ENGINE == SE_SDK2013
#else
	return 0;
#endif // SOURCE_ENGINE > SE_DARKMESSIAH
}
