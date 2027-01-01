#ifndef __NAVBOT_RCNAV_BSP_UTILS_H_
#define __NAVBOT_RCNAV_BSP_UTILS_H_

#include <vector>
#include <span>
#include <bspfile.h>
#include <gamebspfile.h>

namespace rcnav::bsp
{
	/**
	 * @brief Checks if the given lump is compressed.
	 * @param file BSP file span.
	 * @param lump lump to check.
	 * @return True if the given lump is compressed, false otherwise.
	 */
	bool IsLumpCompressed(std::span<const std::byte> file, const lump_t& lump);

	std::size_t DecompressLump(std::span<const std::byte> file, const lump_t& lump, std::unique_ptr<std::byte[]>& out);

	template <typename T>
	inline bool ReadCompressedLump(std::span<const std::byte> file, const lump_t& lump, std::vector<T>& out)
	{
		const auto ofs = static_cast<std::size_t>(lump.fileofs);
		// const auto len = static_cast<std::size_t>(lump.filelen);
		std::unique_ptr<std::byte[]> data;
		const auto len = DecompressLump(file, lump, data);

		if (!data)
		{
			return false;
		}

		const std::size_t count = len / sizeof(T);
		out.resize(count);

		if (count > 0)
		{
			std::memcpy(out.data(), data.get(), count * sizeof(T));
		}

		return true;
	}

	// Copies a lump into a vector of T. Returns false if the lump is out of bounds.
	template <typename T>
	inline bool ReadLump(std::span<const std::byte> file, const lump_t& lump, std::vector<T>& out)
	{
		out.clear();

		if (lump.fileofs < 0 || lump.filelen < 0)
			return false;

#if SOURCE_ENGINE == SE_SDK2013 || SOURCE_ENGINE == SE_TF2 || SOURCE_ENGINE == SE_CSS || SOURCE_ENGINE == SE_DODS
		if (lump.uncompressedSize > 0 && IsLumpCompressed(file, lump))
		{
			return ReadCompressedLump(file, lump, out);
		}
#else
		// uncompressedSize not a thing
		if (IsLumpCompressed(file, lump))
		{
			return ReadCompressedLump(file, lump, out);
		}
#endif // SOURCE_ENGINE == SE_SDK2013 || SOURCE_ENGINE == SE_TF2 || SOURCE_ENGINE == SE_CSS || SOURCE_ENGINE == SE_DODS

		const auto ofs = static_cast<std::size_t>(lump.fileofs);
		const auto len = static_cast<std::size_t>(lump.filelen);
		if (ofs > file.size() || len > file.size() - ofs)
			return false;

		const std::size_t count = len / sizeof(T);
		out.resize(count);
		if (count > 0)
			std::memcpy(out.data(), file.data() + ofs, count * sizeof(T));
		return true;
	}

	// Reads a single trivially copyable value at 'offset' and advances it.
	template <typename T>
	bool ReadValue(std::span<const std::byte> data, size_t& offset, T& out)
	{
		if (offset > data.size() || sizeof(T) > data.size() - offset)
			return false;
		std::memcpy(&out, data.data() + offset, sizeof(T));
		offset += sizeof(T);
		return true;
	}

	// Reads 'count' records of type T into 'out'.
	template <typename T>
	bool ReadArray(std::span<const std::byte> data, size_t& offset, int count, std::vector<T>& out)
	{
		if (count < 0 || offset > data.size())
			return false;

		const size_t count_sz = static_cast<size_t>(count);
		if (count_sz > (data.size() - offset) / sizeof(T))
			return false;

		out.resize(count_sz);
		std::memcpy(out.data(), data.data() + offset, count_sz * sizeof(T));
		offset += count_sz * sizeof(T);
		return true;
	}

	template <typename T>
	int CopyLump(std::span<const std::byte> file, const lump_t& lump, T* dest)
	{
		int count = lump.filelen / static_cast<int>(sizeof(T));
		const auto ofs = static_cast<std::size_t>(lump.fileofs);
		std::memcpy(reinterpret_cast<void*>(dest), file.data() + ofs, static_cast<size_t>(lump.filelen));
		return count;
	}

	template <typename T>
	int CopyVariableLump(std::span<const std::byte> file, const lump_t& lump, std::unique_ptr<T[]>& out)
	{
		out = std::make_unique<T[]>(static_cast<std::size_t>(lump.filelen));
		return CopyLump(file, lump, out.get());
	}
}


#endif // !__NAVBOT_RCNAV_BSP_UTILS_H_
