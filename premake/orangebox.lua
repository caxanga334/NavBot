project "NavBot-ORANGEBOX"
    language "C++"
    kind "SharedLib"
    cppdialect "C++20"
    targetname "navbot.ext.2.ep2"
    defines { "SOURCE_ENGINE=3", "NAVBOT_PCH_FILE=\"navbot_pch_orangebox.h\""  }

    include_hl2sdk("hl2sdk-orangebox")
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
