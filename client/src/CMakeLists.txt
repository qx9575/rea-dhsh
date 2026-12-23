add_library(dhsh_resource
    formats/Apci.cpp
    formats/MapFormats.cpp
    resource/ByteReader.cpp
    resource/NzDecoder.cpp
    resource/PakArchive.cpp
    resource/PakResourceProvider.cpp
)

target_include_directories(dhsh_resource PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

add_library(dhsh_protocol
    network/GameCrypto.cpp
    network/NpcSyncDecoder.cpp
    network/ProtocolReplay.cpp
)

target_include_directories(dhsh_protocol PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

add_library(dhsh_network
    network/GameSession.cpp
    network/GraphKeyDecoder.cpp
    network/OnlineChatWorker.cpp
    network/Win32TcpStream.cpp
)

target_include_directories(dhsh_network PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(dhsh_network PUBLIC ws2_32 dhsh_protocol dhsh_chat)

add_library(dhsh_image
    animation/AnimationClip.cpp
    avatar/Avatar.cpp
    avatar/AvatarCatalog.cpp
    formats/A16.cpp
    formats/Apg.cpp
    formats/Cti.cpp
    formats/Pif.cpp
    platform/WicImage.cpp
)

target_link_libraries(dhsh_image PUBLIC dhsh_resource PRIVATE windowscodecs ole32)

add_library(dhsh_chat
    chat/ChatModel.cpp
    chat/ItemDetail.cpp
    network/ChatMessageDecoder.cpp
)

target_include_directories(dhsh_chat PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

add_library(dhsh_ui
    script/FsLuaHost.cpp
    script/LuaVm.cpp
    script/ScpParser.cpp
    ui/CheckBox.cpp
    ui/ComboBox.cpp
    ui/ImageList.cpp
    ui/ListView.cpp
    ui/ListViewEx.cpp
    ui/LocalRadioGroup.cpp
    ui/MessageBus.cpp
    ui/RateBar.cpp
    ui/RadioGroup.cpp
    ui/RichEdit.cpp
    ui/RichText.cpp
    ui/ScrollControl.cpp
    ui/ScpWindow.cpp
    ui/Spin.cpp
    ui/TreeView.cpp
    ui/TxtList.cpp
    ui/Widget.cpp
)

target_link_libraries(dhsh_ui PUBLIC dhsh_image dhsh_lua514 dhsh_chat PRIVATE gdi32)

add_library(dhsh_audio
    audio/AudioPlayer.cpp
)

target_include_directories(dhsh_audio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(dhsh_audio PUBLIC dhsh_resource
    PRIVATE mfplat mfreadwrite mfuuid xaudio2 ole32)

add_library(dhsh_scene
    render/SoftwareRenderer.cpp
    resource/CachedImageProvider.cpp
    scene/Character.cpp
    scene/CoverMask.cpp
    scene/Entity.cpp
    scene/LocalEntityFactory.cpp
    scene/MapScene.cpp
    scene/NpcRoster.cpp
    scene/PakManObjectProvider.cpp
    scene/SceneObject.cpp
    scene/WorldObjectStore.cpp
    navigation/NavGrid.cpp
    navigation/PathFinder.cpp
)

target_include_directories(dhsh_scene PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(dhsh_scene PUBLIC dhsh_image)

add_library(dhsh_replay
    network/NpcReplayDriver.cpp
)

target_link_libraries(dhsh_replay PUBLIC dhsh_protocol dhsh_scene dhsh_chat)

add_library(dhsh_diagnostics
    diagnostics/Log.cpp
    diagnostics/StartupReport.cpp
)

target_include_directories(dhsh_diagnostics PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

add_library(dhsh_online
    platform/OnlineCredentials.cpp
    platform/OnlineLoginDialogs.cpp
)

target_include_directories(dhsh_online PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(dhsh_online PUBLIC dhsh_network PRIVATE iphlpapi advapi32 user32 gdi32)
target_compile_options(dhsh_online PRIVATE /utf-8)

add_library(dhsh_app
    app/App.cpp
    app/Options.cpp
    input/MapInput.cpp
    platform/D3D11Presenter.cpp
    platform/ItemDetailOverlay.cpp
    platform/MainChatBar.cpp
    platform/MainPanelHost.cpp
    platform/MainToolbarHost.cpp
    platform/ScpChatWindow.cpp
    platform/Win32Window.cpp
)

target_include_directories(dhsh_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(dhsh_app PUBLIC dhsh_scene dhsh_replay dhsh_audio dhsh_ui
    dhsh_diagnostics dhsh_online PRIVATE d3d11 dxgi d3dcompiler gdi32 user32 imm32)
target_compile_definitions(dhsh_app PRIVATE
    DHSH_DEFAULT_CACHE_DIR="${CMAKE_BINARY_DIR}/map-cache"
)

add_executable(dhsh_client
    main.cpp
)

target_link_libraries(dhsh_client PRIVATE dhsh_app)

set_target_properties(dhsh_client PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
