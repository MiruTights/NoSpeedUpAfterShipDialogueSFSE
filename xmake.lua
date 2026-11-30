add_rules("mode.release")
includes("lib/commonlibsf")
set_project("MosherShipDialogueStop")
set_version("1.0.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

target("MosherShipDialogueStop")
    add_rules("commonlibsf.plugin", {
        name = "MosherShipDialogueStop",
        author = "Mosher",
        description = "Keep the player ship stopped after ship dialogue"
    })
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")


