add_library(kio_rclonemount MODULE
    main.cpp
    rclonemountworker.cpp
    rclonemountworker.h
)

ecm_qt_declare_logging_category(kio_rclonemount
    HEADER rclonemount_debug.h
    IDENTIFIER RCLONEMOUNT_LOG
    CATEGORY_NAME kf.kio.workers.rclonemount
    DEFAULT_SEVERITY Info
    DESCRIPTION "KIO worker for rclone automount points"
)

# Permite que o moc encontre o rclonemount.json referenciado em main.cpp
target_include_directories(kio_rclonemount PRIVATE ${CMAKE_SOURCE_DIR})

target_link_libraries(kio_rclonemount
    Qt6::Core
    KF6::ConfigCore
    KF6::KIOCore
)

# PREFIX "" evita o "lib" padrão do Linux: o plugin precisa se chamar
# rclonemount.so (como em "exec": "kf6/kio/rclonemount"), não librclonemount.so
set_target_properties(kio_rclonemount PROPERTIES
    OUTPUT_NAME "rclonemount"
    PREFIX ""
)

install(TARGETS kio_rclonemount DESTINATION ${KDE_INSTALL_PLUGINDIR}/kf6/kio)
