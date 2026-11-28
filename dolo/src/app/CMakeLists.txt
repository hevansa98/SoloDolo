# The composition layer: configuration (the one place that knows about the YAML file) and the stream definitions
# (the one place that knows which domain data becomes which stream). Depends on gnss, adsb and server.
dolo_library(dolo_app config.cpp streams.cpp)
target_link_libraries(dolo_app PUBLIC dolo_gnss dolo_server dolo_io PRIVATE yaml-cpp)

# main.cpp only wires the components together.
add_executable(dolo main.cpp)
target_link_libraries(dolo PRIVATE dolo_app dolo_adsb dolo_gnss dolo_server dolo_io dolo_core)

install(TARGETS dolo RUNTIME DESTINATION bin)
