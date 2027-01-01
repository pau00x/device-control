#pragma once
// The interface is in Spanish on a Windows in Spanish, and in English on the rest. Both texts go side by side where they
// are used: T(L"Salir", L"Exit").
bool Spanish();
inline const wchar_t* T(const wchar_t* spanish, const wchar_t* english) { return Spanish() ? spanish : english; }
