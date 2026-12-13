# Writes INPUT as a C byte array named NAME into OUTPUT
# Usage: cmake -DINPUT=<file> -DOUTPUT=<header> -DNAME=<symbol> -P embed_file.cmake

file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" hexLength)
if(hexLength EQUAL 0)
	message(FATAL_ERROR "Empty input file: ${INPUT}")
endif()

# 32 bytes per line
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){32})" "\\1\n\t" bytes "${bytes}")

file(WRITE "${OUTPUT}"
	"// Generated from ${INPUT}\n"
	"#pragma once\n\n"
	"static const unsigned char ${NAME}[] =\n{\n\t${bytes}\n};\n"
)
