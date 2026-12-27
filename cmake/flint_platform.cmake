set(FLINT_PLATFORM_DIR "${CMAKE_CURRENT_LIST_DIR}/../platform" CACHE PATH "IgniteSDK checkout (defaults to the pinned submodule)")
if(NOT EXISTS "${FLINT_PLATFORM_DIR}/include/flint/contracts.h")
    message(FATAL_ERROR "Initialize IgniteSDK: git submodule update --init --recursive")
endif()

# The sensor broker/runtime and on-device packages share one versioned contract.
file(READ "${FLINT_PLATFORM_DIR}/include/flint/contracts.h" _flint_contract_line)
if(NOT _flint_contract_line MATCHES "ContractRevision[ \t]*=[ \t]*0x20261115[ \t]*;")
    message(FATAL_ERROR "FlinT OS requires IgniteSDK ContractRevision 0x20261115. Initialize the checked-in platform submodule. An explicit -DFLINT_PLATFORM_DIR=../Flint-IgniteSDK override must use a matching checkout.")
endif()
if(NOT _flint_contract_line MATCHES "DeviceProfile[ \t]*=[ \t]*\"flint_spark\"[ \t]*;")
    message(FATAL_ERROR "FlinT OS requires the flint_spark SDK device profile. Update the platform submodule or your FLINT_PLATFORM_DIR checkout.")
endif()
