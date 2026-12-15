rmlui = {
	source = path.join(dependencies.basePath, "rmlui"),
}

function rmlui.includes()
	includedirs {
		path.join(rmlui.source, "Include"),
		path.join(rmlui.source, "Backends"),
	}
	-- Keep the renderer and launcher capability checks in sync. Mesa's software
	-- renderer can support 4x MSAA while rejecting the upstream 2x default.
	defines { "RMLUI_STATIC_LIB", "NUM_MSAA_SAMPLES=4" }
end

function rmlui.import()
	rmlui.includes()
	links { "rmlui", "freetype", "d3d11", "dxgi", "d3dcompiler", "windowscodecs", "shlwapi", "imm32" }
end

function rmlui.project()
	project "rmlui"
		kind "StaticLib"
		language "C++"
		warnings "Off"
		rmlui.includes()
		freetype.includes()

		-- Use RmlUi's own precompiled header for Core, preserving the backends' include order.
		local core = path.join(rmlui.source, "Source/Core")
		includedirs { core }
		pchheader "precompiled.h"
		pchsource(path.join(core, "Core.cpp"))

		filter "files:**/Source/Core/**.cpp"
			forceincludes { "precompiled.h" }
		filter "files:**/Backends/**.cpp"
			enablepch "Off"
		filter {}

		defines { 'RMLUI_VERSION="6.3"', "RMLUI_FONT_ENGINE_FREETYPE", "NOMINMAX" }
		files {
			path.join(rmlui.source, "Include/**.h"),
			path.join(core, "precompiled.h"),
			path.join(core, "**.cpp"),
			path.join(rmlui.source, "Backends/RmlUi_Platform_Win32.cpp"),
			path.join(rmlui.source, "Backends/RmlUi_Renderer_DX11.cpp"),
		}
		removefiles {
			path.join(core, "precompiled.cpp"),
			path.join(core, "Elements/ElementLottie.cpp"),
			path.join(core, "Elements/ElementSVG.cpp"),
		}
end

table.insert(dependencies, rmlui)
