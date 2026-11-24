STORM_SETUP(
    TARGET_NAME input
    TYPE library
    DEPENDENCIES ${SDL2_LIBRARIES} util
)
if(APPLE)
    target_sources(input PRIVATE src/cocoa_menu_wheel.mm)
    target_link_libraries(input PRIVATE "-framework AppKit")
endif()
