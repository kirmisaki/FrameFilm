file(GLOB LIB_SRCS "src/*.cpp")

idf_component_register(SRCS ${LIB_SRCS}
                       INCLUDE_DIRS "src")
