cmake_minimum_required(VERSION 3.20)
project(store-catalog-service VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Drogon CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
add_executable(store-catalog-service main.cpp catalog/CatalogHttp.cpp
    catalog/CatalogPolicy.cpp third_party/qrcodegen/qrcodegen.cpp)
target_link_libraries(store-catalog-service PRIVATE Drogon::Drogon OpenSSL::Crypto)
if(MSVC)
    target_compile_options(store-catalog-service PRIVATE /W4 /utf-8)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(catalog-policy-test tests/catalog_policy_test.cpp catalog/CatalogPolicy.cpp
        third_party/qrcodegen/qrcodegen.cpp)
    target_include_directories(catalog-policy-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(catalog-policy-test PRIVATE Drogon::Drogon OpenSSL::Crypto)
    add_test(NAME catalog-policy COMMAND catalog-policy-test)
endif()
