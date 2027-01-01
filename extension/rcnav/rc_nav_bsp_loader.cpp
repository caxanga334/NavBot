#include NAVBOT_PCH_FILE
#include <util/timers.h>
#include "rc_nav_manager.h"
#include "rc_bsp_utils.h"
#include "rc_nav_bsp_loader.h"

CRCBSPLoader::CRCBSPLoader()
{
	m_blocksize = 0;
	m_isparsed.store(false);
}

void CRCBSPLoader::LoadBSPFile()
{
	char mapname[256];
	ke::SafeSprintf(mapname, sizeof(mapname), "%s", gamehelpers->GetCurrentMap());
	char mappath[PLATFORM_MAX_PATH];
	std::memset(mappath, 0, sizeof(mappath));

#if SOURCE_ENGINE > SE_ORANGEBOX
	servergamedll->PrepareLevelResources(mapname, sizeof(mapname), mappath, sizeof(mappath));

	if (mappath[0] == '\0')
	{
		ke::SafeSprintf(mappath, sizeof(mappath), "maps/%s.bsp", mapname);
	}
#else
	// source 2004/2007
	ke::SafeSprintf(mappath, sizeof(mappath), "maps/%s.bsp", mapname);
#endif

	META_CONPRINTF("[Recast]: Loading BSP file: %s \n", mappath);
	m_mappath.assign(mappath);

	FileAsyncRequest_t ar;
	ar.pContext = reinterpret_cast<void*>(this);
	ar.pData = nullptr; // let engine allocate it
	ar.flags = 0;
	ar.nOffset = 0;
	ar.nBytes = 0;
	ar.pfnCallback = CRCBSPLoader::BSPFileReadCallback;
	ar.pszFilename = m_mappath.data();
	ar.pszPathID = "GAME";
	ar.priority = 0;
	filesystem->AsyncRead(ar, nullptr);
}

#if 0
// we're getting static prop collision data via engine interfaces

// Reads 'count' prop records stored in layout PropT and converts each to StaticPropLump_t.
template <typename PropT>
bool ReadPropRecords(std::span<const std::byte> data, size_t& offset, int count, std::vector<StaticPropLump_t>& out)
{
	std::vector<PropT> raw;
	if (!rcnav::bsp::ReadArray(data, offset, count, raw))
		return false;

	out.clear();
	out.reserve(raw.size());
	for (const PropT& r : raw)
	{
		StaticPropLump_t p{};
		p = r;          // uses the operator= overloads from gamebspfile.h
		out.push_back(p);
	}
	return true;
}

// Checks that every prop refers to valid dictionary and leaf entries.
static bool ValidateStaticProps(const CRCMapMesh::StaticPropData& d)
{
	for (const StaticPropLump_t& p : d.props)
	{
		if (p.m_PropType >= d.dict.size())
			return false;

		const size_t firstLeaf = p.m_FirstLeaf;
		const size_t leafCount = p.m_LeafCount;
		if (firstLeaf + leafCount > d.leaves.size())
			return false;
	}
	return true;
}

// 'payload' is the sprp sub-lump data (entry.fileofs / entry.filelen already applied).
std::optional<CRCMapMesh::StaticPropData> CRCMapMesh::ParseStaticPropsLump(std::span<const std::byte> payload, std::uint16_t version)
{
	StaticPropData result;
	size_t offset = 0;

	// 1. Model dictionary
	int dictCount = 0;
	if (!rcnav::bsp::ReadValue(payload, offset, dictCount) ||
		!rcnav::bsp::ReadArray(payload, offset, dictCount, result.dict))
		return std::nullopt;

	// 2. Leaf list
	int leafCount = 0;
	if (!rcnav::bsp::ReadValue(payload, offset, leafCount) ||
		!rcnav::bsp::ReadArray(payload, offset, leafCount, result.leaves))
		return std::nullopt;

	// 3. Prop records (layout depends on the sub-lump version)
	int propCount = 0;
	if (!rcnav::bsp::ReadValue(payload, offset, propCount))
		return std::nullopt;

	bool ok = false;
	switch (version)
	{
	case 4:  ok = ReadPropRecords<StaticPropLumpV4_t>(payload, offset, propCount, result.props); break;
	case 5:  ok = ReadPropRecords<StaticPropLumpV5_t>(payload, offset, propCount, result.props); break;
	case 6:  ok = ReadPropRecords<StaticPropLumpV6_t>(payload, offset, propCount, result.props); break;
	case 10: ok = ReadPropRecords<StaticPropLump_t>(payload, offset, propCount, result.props);   break;
	default: return std::nullopt; // unknown version: do not guess the layout
	}
	if (!ok || !ValidateStaticProps(result))
		return std::nullopt;

	return result;
}

void ParseGameLump(const std::span<const std::byte> file, const dheader_t& header)
{
	const lump_t& gameLump = header.lumps[LUMP_GAME_LUMP];
	if (gameLump.fileofs < 0 || gameLump.filelen < static_cast<int>(sizeof(int)))
		return;

	const auto gameLumpEnd = static_cast<std::size_t>(gameLump.fileofs) + static_cast<std::size_t>(gameLump.filelen);
	if (gameLumpEnd > file.size())
		return;

	const auto gameLumpData = file.subspan(gameLump.fileofs, gameLump.filelen);

	int lumpCount;
	std::memcpy(&lumpCount, gameLumpData.data(), sizeof(lumpCount));
	if (lumpCount < 0)
		return;

	for (int i = 0; i < lumpCount; ++i)
	{
		const std::size_t entryOffset = sizeof(int) + static_cast<std::size_t>(i) * sizeof(dgamelump_t);
		if (entryOffset + sizeof(dgamelump_t) > gameLumpData.size())
			break;

		dgamelump_t entry;
		std::memcpy(&entry, gameLumpData.data() + entryOffset, sizeof(entry));

		if (entry.fileofs < 0 || entry.filelen < 0)
			continue;

		const auto entryEnd = static_cast<std::size_t>(entry.fileofs) + static_cast<std::size_t>(entry.filelen);
		if (entryEnd > file.size())
			continue;

		const auto payload = file.subspan(entry.fileofs, entry.filelen);

		switch (entry.id)
		{
		case GAMELUMP_STATIC_PROPS:
		{
			auto data = ParseStaticPropsLump(payload, entry.version);

			if (data.has_value())
			{
				m_bspstaticprops = std::move(*data);
			}

			break;
		}
		default:
			// Detail props (GAMELUMP_DETAIL_PROPS), occluders, etc.
			break;
		}
	}
}

#endif // 0

void CRCBSPLoader::ParseBSPFile()
{
	const std::span<const std::byte> file(reinterpret_cast<const std::byte*>(m_blockdata.get()), m_blocksize);

	dheader_t header;
	std::memcpy(&header, file.data(), sizeof(header));

	if (header.ident != IDBSPHEADER)
	{
		constexpr int ident = IDBSPHEADER;
		smutils->LogError(myself, "BSP loader: BSP header mismatch! Got \'%i\' Expected \'%i\'", header.ident, ident);
		return;
	}

	std::memcpy(&m_bspheader, file.data(), sizeof(m_bspheader));
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_MODELS], m_bspmodels);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_PLANES], m_bspplanes);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_NODES], m_bspnodes);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_VERTEXES], m_bspvertexes);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_FACES], m_bspfaces);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_ORIGINALFACES], m_bsporiginalfaces);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_LEAFFACES], m_bspleaffaces);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_LEAFBRUSHES], m_bspleafbrushes);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_SURFEDGES], m_bspsurfedges);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_PRIMITIVES], m_bspprimitives);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_PRIMINDICES], m_bspprimindices);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_PRIMVERTS], m_bspprimverts);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_EDGES], m_bspedges);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_BRUSHES], m_bspbrushes);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_BRUSHSIDES], m_bspbrushsides);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_TEXDATA], m_bsptexdata);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_TEXINFO], m_bsptexinfo);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_TEXDATA_STRING_DATA], m_bsptexdatastringdata);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_TEXDATA_STRING_TABLE], m_bsptexdatastringtable);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_ENTITIES], m_bspentdata);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_DISPINFO], m_bspdispinfo);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_DISP_VERTS], m_bspdispvert);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_DISP_TRIS], m_bspdisptri);
	rcnav::bsp::ReadLump(file, header.lumps[LUMP_PHYSCOLLIDE], m_bspphyscol);
	// m_bspphyscollidesize = rcnav::bsp::CopyVariableLump(file, header.lumps[LUMP_PHYSCOLLIDE], m_bspphyscollide);

	// ParseGameLump(file, header);

	// dealloc the buffer used to store the raw BSP data
	m_blockdata.reset(nullptr);
	m_blocksize = 0;
	m_isparsed.store(true);

	CTimerSystem::Get()->CreateTimer([](const std::any& data) {
		CRCNavmeshManager::Get()->OnMapParsed();
		return false;
	}, 0.1f);
}

void CRCBSPLoader::Reset()
{
	m_blockdata.reset(nullptr);
	m_blocksize = 0;
	m_isparsed.store(false);
	m_mappath.clear();
	m_bspmodels.clear();
	m_bspplanes.clear();
	m_bspnodes.clear();
	m_bspvertexes.clear();
	m_bspfaces.clear();
	m_bsporiginalfaces.clear();
	m_bspleaffaces.clear();
	m_bspleafbrushes.clear();
	m_bspsurfedges.clear();
	m_bspprimitives.clear();
	m_bspprimverts.clear();
	m_bspprimindices.clear();
	m_bspedges.clear();
	m_bspbrushes.clear();
	m_bspbrushsides.clear();
	m_bsptexdata.clear();
	m_bsptexinfo.clear();
	m_bsptexdatastringdata.clear();
	m_bsptexdatastringtable.clear();
	m_bspentdata.clear();
	m_bspdispinfo.clear();
	m_bspdispvert.clear();
	m_bspdisptri.clear();
}

void CRCBSPLoader::BSPFileReadCallback(const FileAsyncRequest_t& request, int nBytesRead, FSAsyncStatus_t err)
{
	// META_CONPRINTF("FileReadCallback: %s\n  bytes read: %i\n  error: %i\n", request.pszFilename, nBytesRead, static_cast<int>(err));

	if (err != FSAsyncStatus_t::FSASYNC_OK)
	{
		// TO-DO: Yell
		return;
	}

	CRCBSPLoader* loader = reinterpret_cast<CRCBSPLoader*>(request.pContext);
	loader->m_blocksize = static_cast<std::size_t>(nBytesRead) + 1U;
	loader->m_blockdata = std::make_unique<char[]>(loader->m_blocksize);
	// copy the raw data into our own buffer
	std::memcpy(reinterpret_cast<void*>(loader->m_blockdata.get()), request.pData, static_cast<std::size_t>(nBytesRead));
	loader->ParseBSPFile();
}
