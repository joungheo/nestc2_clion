#### JO added (2026-12-17, docs/evta_model_zoo.md): torchvision inception_v3 (299 x 299 input: SIZE=299) (IMAGENET1K_V1) on one EVTA, to see how models other than the
#### optimized ones run and to compare with the AMD DPU's Model Zoo numbers. Same input / output as Resnet50TvTest's resnet50.onnx
#### (vtabundles_xcmpl/export_tv_model.py inception_v3 <out> 299), so the mains and multi_model.h are links to Resnet50TvTest's and the bundle is
#### named resnet50 (-network-name=resnet50). Test set: ImageNet val, torchvision preprocessing (imagenet_eval/eval_sets.txt).
#### Generated with vtabundles_xcmpl/gen_tvzoo_bundle.sh resnet101 TvInceptionV3Test (no cmake rules here, as Resnet50TvTest).
#### The add_executable / add_nestc_test lines below are what vtabundles_xcmpl/collect_hw_bundles.py reads.
if(NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/resnet50.cpp)
    message(STATUS "TvInceptionV3Test: no generated bundle (vtabundles_xcmpl/gen_tvzoo_bundle.sh resnet101 TvInceptionV3Test), skipped")
    return()
endif()

INCLUDE_DIRECTORIES(${CMAKE_CURRENT_BINARY_DIR})
add_executable(vtaTvInceptionV3Bundle caffe2_resnet50Main.cpp ${CMAKE_CURRENT_BINARY_DIR}/resnet50.cpp)
add_dependencies(vtaTvInceptionV3Bundle ${BUNDLE_DEPENDS})
target_link_libraries(vtaTvInceptionV3Bundle VTABundle png ${BUNDLE_LINK_LIB})
set_target_properties(vtaTvInceptionV3Bundle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(NESTC_EVTA_RUN_WITH_GENERIC_BUNDLE)
    add_nestc_test(ZCU102 NAME vtaTvInceptionV3Bundle COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vtaTvInceptionV3Bundle USE_SH 1 PARAMS ${GLOW_SOURCE_DIR}/tests/images/imagenet/cat_285.png)
else()
    add_nestc_test(NAME vtaTvInceptionV3Bundle COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vtaTvInceptionV3Bundle USE_SH 1 PARAMS ${GLOW_SOURCE_DIR}/tests/images/imagenet/cat_285.png)
endif()
