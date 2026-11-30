// ---------------------------------------------------------------------------
// altsound_csv_parser.hpp
//
// Parser for legacy and traditional AltSound format CSV files
// ---------------------------------------------------------------------------
// license:BSD-3-Clause
// copyright-holders:Carsten W�chter, Dave Roscoe
// ---------------------------------------------------------------------------

#ifndef ALTSOUND_CSV_PARSER_HPP
#define ALTSOUND_CSV_PARSER_HPP
#if !defined(__GNUC__) || (__GNUC__ == 3 && __GNUC_MINOR__ >= 4) || (__GNUC__ >= 4)	// GCC supports "pragma once" correctly since 3.4
#pragma once
#endif

#if _MSC_VER >= 1700
 #ifdef inline
  #undef inline
 #endif
#endif

#include "altsound_data.hpp"

using std::string;

//extern string get_vpinmame_path();

// ---------------------------------------------------------------------------
// Class definitions
// ---------------------------------------------------------------------------

class AltsoundCsvParser {
public: // methods

	// Standard constructor
	explicit AltsoundCsvParser(const std::filesystem::path& altsound_path_in);

	bool parse(std::vector<AltsoundSampleInfo>& samples_out);

public: // data

protected:

	// Default constructor
	AltsoundCsvParser() {/* not used */ }

	// Copy constructor
	AltsoundCsvParser(AltsoundCsvParser&) {/* not used */ }

private: // functions

	// column names of the header row (upper case)
	static std::vector<string> parseHeader(string line);

	// parse one of the optional columns after FNAME
	static void parseOptionalField(const string& column, const string& value, AltsoundSampleInfo& entry);

private: // data

	std::filesystem::path altsound_path;
	std::filesystem::path filename;
};

#endif // ALTSOUND_CSV_PARSER_HPP
