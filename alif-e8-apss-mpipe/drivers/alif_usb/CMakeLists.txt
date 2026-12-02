# SPDX-License-Identifier: Apache-2.0
if(CONFIG_FACE_USB OR CONFIG_FACE_SDS OR CONFIG_FACE_DYNAMIC)
  target_sources(app PRIVATE udc_dwc3.c)
  target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/usb/udc)
endif()
