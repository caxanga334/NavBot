#ifndef __NAVBOT_RCNAV_BSP_LOADER_H_
#define __NAVBOT_RCNAV_BSP_LOADER_H_

#include <bspfile.h>
#include <gamebspfile.h>

// Loads BSP lumps
class CRCBSPLoader
{
public:
	CRCBSPLoader();
	~CRCBSPLoader() = default;

	struct StaticPropData
	{
		std::vector<StaticPropDictLump_t>  dict;
		std::vector<StaticPropLeafLump_t>  leaves;
		std::vector<StaticPropLump_t>      props;

		void clear()
		{
			dict.clear();
			leaves.clear();
			props.clear();
		}
	};

	// loads the BSP file of the current map
	void LoadBSPFile();
	// parses the loaded BSP file data
	void ParseBSPFile();
	// Returns true if the BSP file is loaded and parsed
	bool IsBSPParsed() const { return m_isparsed.load(); }
	// Unloads the BSP data.
	void Reset();

	auto& GetBSPHeader() const { return m_bspheader; }
	auto& GetBSPModels() const { return m_bspmodels; }
	auto& GetBSPPlanes() const { return m_bspplanes; }
	auto& GetBSPVertexes() const { return m_bspvertexes; }
	auto& GetBSPFaces() const { return m_bspfaces; }
	auto& GetBSPSurfaceEdges() const { return m_bspsurfedges; }
	auto& GetBSPEdges() const { return m_bspedges; }
	auto& GetBSPTextureInfo() const { return m_bsptexinfo; }
	auto& GetBSPTextureData() const { return m_bsptexdata; }
	auto& GetBSPBrushes() const { return m_bspbrushes; }
	auto& GetBSPBrushSides() const { return m_bspbrushsides; }
	auto& GetBSPDisplacementsInfo() const { return m_bspdispinfo; }
	auto& GetBSPDisplacementsVerts() const { return m_bspdispvert; }
	auto& GetBSPDisplacementsTris() const { return m_bspdisptri; }
	auto& GetBSPPhysCollision() const { return m_bspphyscol; }

private:
	std::atomic_bool m_isparsed; // tracks if we parsed the BSP data
	std::string m_mappath; // path to bspfile
	std::unique_ptr<char[]> m_blockdata; // bsp file contents
	std::size_t m_blocksize; // size of m_blockdata
	// BSP lump data
	dheader_t m_bspheader;
	std::vector<dmodel_t> m_bspmodels;
	std::vector<dplane_t> m_bspplanes;
	std::vector<dnode_t> m_bspnodes;
	std::vector<dvertex_t> m_bspvertexes;
	std::vector<dface_t> m_bspfaces;
	std::vector<dface_t> m_bsporiginalfaces;
	std::vector<unsigned short> m_bspleaffaces;
	std::vector<unsigned short> m_bspleafbrushes;
	std::vector<int> m_bspsurfedges;
	std::vector<dprimitive_t> m_bspprimitives;
	std::vector<dprimvert_t> m_bspprimverts;
	std::vector<unsigned short> m_bspprimindices;
	std::vector<dedge_t> m_bspedges;
	std::vector<dbrush_t> m_bspbrushes;
	std::vector<dbrushside_t> m_bspbrushsides;
	std::vector<dtexdata_t> m_bsptexdata;
	std::vector<texinfo_t> m_bsptexinfo;
	std::vector<char> m_bsptexdatastringdata;
	std::vector<int> m_bsptexdatastringtable;
	std::vector<char> m_bspentdata;
	std::vector<ddispinfo_t> m_bspdispinfo;
	std::vector<CDispVert> m_bspdispvert;
	std::vector<CDispTri> m_bspdisptri;
	std::vector<byte> m_bspphyscol;
	// StaticPropData m_bspstaticprops;

	static void BSPFileReadCallback(const FileAsyncRequest_t& request, int nBytesRead, FSAsyncStatus_t err);
};


#endif // !__NAVBOT_RCNAV_BSP_LOADER_H_
