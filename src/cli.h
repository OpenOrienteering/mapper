/*
 *    Copyright 2026 Michael Behrens
 *    Copyright 2026 Kai Pastor
 *
 *    This file is part of OpenOrienteering.
 *
 *    OpenOrienteering is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    OpenOrienteering is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU General Public License for more details.
 *
 *    You should have received a copy of the GNU General Public License
 *    along with OpenOrienteering.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef OPENORIENTEERING_CLI_H
#define OPENORIENTEERING_CLI_H

namespace OpenOrienteering {

namespace cli {

enum CliError : int {
	NoError        = 0,
	WrongPosition  = 1,
	NoCommand      = 2,
	InvalidOption  = 3,
	UnknownOption  = 4,
	MissingOptions = 5,
	OtherError     = 99
};

bool isRequested(int argc, char** argv);

int main(int argc, char** argv);

}  // namespace cli

}  // namespace OpenOrienteering

#endif
