# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

cmake_minimum_required(VERSION 3.16)
# mi-gadget: comandos de producto propios (components/mi_lan: lan.udp). Sin
# CONFIG_MI_LAN_UDP_ENABLE no registran ni atienden nada. Un -D explícito gana.
if(NOT DEFINED PRODUCT_CONTROL_COMPONENT)
    set(PRODUCT_CONTROL_COMPONENT mi_lan)
    set(PRODUCT_CONTROL_EXTENSION_HEADER "mi_lan_control.h")
    set(PRODUCT_CONTROL_EXTENSION_IMPL "mi_lan_control_impl.inc")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/cmake/project.cmake")
project(muse-gadget)
include("${CMAKE_CURRENT_LIST_DIR}/cmake/validate_config.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/esp_lvgl_adapter_fix.cmake")   # its pause handshake (AGENTS.md)
