#pragma once

namespace SaferSaving
{
// press, hold or release; IsQuicksavePress keeps the press only
bool IsQuicksaveEvent(const RE::InputEvent& a_event);

bool IsQuicksavePress(const RE::InputEvent& a_event);

void RegisterInputListener();
} // namespace SaferSaving
