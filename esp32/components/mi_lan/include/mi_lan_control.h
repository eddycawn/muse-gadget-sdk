// mi-gadget: punto de extensión de comandos de producto (main/CMakeLists.txt:117-131).
// Solo lo incluye main/noise_control.cpp (C++), por PRODUCT_CONTROL_EXTENSION_HEADER.
#pragma once

#include "mi_lan_cmd.h"

#define PRODUCT_CONTROL_REGISTER_COMMANDS(commands) mi_lan_register_commands(commands)
#define PRODUCT_CONTROL_INVOKE(command, params, session_generation, request_id) \
    mi_lan_invoke((command), (params), (session_generation), (request_id), noise_ctrl_send_command_result)
