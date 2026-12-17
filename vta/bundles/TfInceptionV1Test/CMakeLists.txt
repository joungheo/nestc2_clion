#### JO added (2026-12-17, docs/evta_model_zoo.md): TF-slim inception_v1 (the float model of the AMD Model Zoo's tf_ entry) on one EVTA, to see how models other than the
#### optimized ones run and to compare with the AMD DPU's Model Zoo numbers. Same input / output as Resnet50TvTest's resnet50.onnx
#### (vtabundles_xcmpl/export_tfslim_model.py inception_v1), so the mains and multi_model.h are links to Resnet50TvTest's and the bundle is
#### named resnet50 (-network-name=resnet50). Test set: ImageNet val, torchvision preprocessing (imagenet_eval/eval_sets.txt).
#### Generated with vtabundles_xcmpl/gen_tvzoo_bundle.sh gen TfInceptionV1Test (no cmake rules here, as Resnet50TvTest).
#### The add_executable / add_nestc_test lines below are what vtabundles_xcmpl/collect_hw_bundles.py reads.
if(NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/resnet50.cpp)
    message(STATUS "TfInceptionV1Test: no generated bundle (vtabundles_xcmpl/gen_tvzoo_bundle.sh gen TfInceptionV1Test), skipped")
    return()
endif()

INCLUDE_DIRECTORIES(${CMAKE_CURRENT_BINARY_DIR})
add_executable(vtaTfInceptionV1Bundle caffe2_resnet50Main.cpp ${CMAKE_CURRENT_BINARY_DIR}/resnet50.cpp)
add_dependencies(vtaTfInceptionV1Bundle ${BUNDLE_DEPENDS})
target_link_libraries(vtaTfInceptionV1Bundle VTABundle png ${BUNDLE_LINK_LIB})
set_target_properties(vtaTfInceptionV1Bundle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(NESTC_EVTA_RUN_WITH_GENERIC_BUNDLE)
    add_nestc_test(ZCU102 NAME vtaTfInceptionV1Bundle COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vtaTfInceptionV1Bundle USE_SH 1 PARAMS ${GLOW_SOURCE_DIR}/tests/images/imagenet/cat_285.png)
else()
    add_nestc_test(NAME vtaTfInceptionV1Bundle COMMAND ${CMAKE_CURRENT_BINARY_DIR}/vtaTfInceptionV1Bundle USE_SH 1 PARAMS ${GLOW_SOURCE_DIR}/tests/images/imagenet/cat_285.png)
endif()
