project "NavBot-SWARM"
    language "C++"
    kind "SharedLib"
    cppdialect "C++20"
    targetname "navbot.ext.2.swarm"
    defines { "SOURCE_ENGINE=17", "NAVBOT_PCH_FILE=\"navbot_pch_swarm.h\""  }

    include_hl2sdk("hl2sdk-swarm")
    include_sm()
    include_mms()
    include_thidparty()

	includedirs { 
        "../build/navbot_pch_*/**",
        "../extension",
        "../versioning/include",
        "../build/includes",
	}

	files {
        "../extension/**.h",
        "../extension/**.cpp",
        "../build/includes/**.h",
        path.join(Path_SM, "public", "smsdk_ext.cpp"),
	}

    sources_thidparty()
    add_misc_files()
	common_defines()

    -- reset filter    
    filter {}
        defines { "INFESTED_DLL" }

    filter {}
        defines { "_GLIBCXX_USE_CXX11_ABI=0" }