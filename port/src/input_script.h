// input_script.h - Scripted gamepad input (see input_script.cpp).
#pragma once

#include <string>

namespace ao2::input
{
  // Any thread: appends steps (the input.script syntax) to the running script.
  void Run(const std::string &script);
} // namespace ao2::input
