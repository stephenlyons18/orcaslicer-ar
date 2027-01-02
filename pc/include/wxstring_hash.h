// EditFilament.cpp names an iterator of a map keyed by the engine's stand-in for wxString without the map's own hash. Android's
// library takes that; GNU's wants a hash, and one it calls slow like that of std::string, or the iterator is of another type.
#pragma once
#include <functional>
#include <string>
#include <wx/string.h>
template <> struct std::hash<wxString> : std::hash<std::string> {};
template <> struct std::__is_fast_hash<std::hash<wxString>> : std::false_type {};
