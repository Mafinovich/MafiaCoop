add_library(MafiaCoopClient SHARED
    main.cpp
    log.cpp
    combat.cpp
    gunfire.cpp
    arms.cpp
    police.cpp
    respawn.cpp
    menus.cpp
    config.cpp
    autostart.cpp
    profile.cpp
    MafiaCoop.rc
    notices.cpp
    dev_tools.cpp
    world_dev.cpp
    game_version.cpp
    display.cpp
    multi_instance.cpp
    window.cpp
    view.cpp
    fonts.cpp
    hud.cpp
    chat.cpp
    commands.cpp
    events.cpp
    language.cpp
    net/session.cpp
    players/nicknames.cpp
    players/skins.cpp
    players/map_marks.cpp
    players/remote_players.cpp
    players/roster.cpp
    players/weapon_drops.cpp
    players/throwables.cpp
    vehicles/remote_cars.cpp
    vehicles/start_place.cpp
    vehicles/free_place.cpp
    vehicles/car_damage.cpp
    vehicles/car_motion.cpp
    vehicles/car_snapshot.cpp
    vehicles/railways.cpp
    vehicles/railways_dev.cpp
    vehicles/bridges.cpp
    vehicles/bridges_dev.cpp
    traffic/population_diag.cpp
    traffic/traffic.cpp
    traffic/pedestrians.cpp
    traffic/ai_humans.cpp
    game/engine.cpp
    entities/entities.cpp
)

set_target_properties(MafiaCoopClient PROPERTIES
    OUTPUT_NAME "MafiaCoop"
    SUFFIX ".asi"
)

target_include_directories(MafiaCoopClient PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/mafia-sdk
    ${CMAKE_SOURCE_DIR}/third_party/enet/include
)

target_compile_definitions(MafiaCoopClient PRIVATE
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

# The SDK is written against old permissive MSVC and uses inline __asm
target_compile_options(MafiaCoopClient PRIVATE /MP /permissive /W3 /utf-8 /wd4828)

target_link_libraries(MafiaCoopClient PRIVATE minhook enet ws2_32 winmm dxguid)

# Only the name of the .pdb in the .asi, not the folder it was built in
target_link_options(MafiaCoopClient PRIVATE /PDBALTPATH:MafiaCoop.pdb)

if(EXISTS "${MAFIA_DEV_DIR}/Game.exe")
    add_custom_command(TARGET MafiaCoopClient POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${MAFIA_DEV_DIR}/scripts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:MafiaCoopClient>" "${MAFIA_DEV_DIR}/scripts/"
        COMMENT "Copying MafiaCoop.asi into the dev game folder"
    )
    # Not in the public sources (NOTICE.txt)
    if(EXISTS "${CMAKE_SOURCE_DIR}/assets/fonts.zip")
        add_custom_command(TARGET MafiaCoopClient POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${MAFIA_DEV_DIR}/scripts/MafiaCoop"
            COMMAND ${CMAKE_COMMAND} -E chdir "${MAFIA_DEV_DIR}/scripts/MafiaCoop" ${CMAKE_COMMAND} -E tar xf "${CMAKE_SOURCE_DIR}/assets/fonts.zip"
        )
    endif()
endif()
