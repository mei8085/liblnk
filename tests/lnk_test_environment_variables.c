/*
 * Library integration test for the environment variables location and
 * icon location strings data blocks
 *
 * Copyright (C) 2009-2026, Joachim Metz <joachim.metz@gmail.com>
 *
 * Refer to AUTHORS for acknowledgements.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <common.h>
#include <file_stream.h>
#include <narrow_string.h>
#include <system_string.h>
#include <types.h>

#if defined( HAVE_STDLIB_H ) || defined( WINAPI )
#include <stdlib.h>
#endif

#include "lnk_test_libcerror.h"
#include "lnk_test_liblnk.h"
#include "lnk_test_macros.h"
#include "lnk_test_unused.h"

/* The deprecated declarations are ignored so that the deprecated public
 * environment variables location convenience functions can be exercised.
 */
#if defined( __clang__ )
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined( __GNUC__ )
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include "../liblnk/liblnk_data_block.h"
#include "../liblnk/liblnk_definitions.h"
#include "../liblnk/liblnk_strings_data_block.h"

/* The fixture file names relative to the fixture directory.
 */
#define LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_CONSISTENT \
	"consistent_strings.lnk"
#define LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_DIVERGENT \
	"divergent_strings.lnk"
#define LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_ANSI_ONLY \
	"ansi_only_strings.lnk"
#define LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_UNTERMINATED \
	"unterminated_strings.lnk"
#define LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_ICON_STRING_DATA \
	"icon_string_data.lnk"

/* The strings stored in the consistent fixture. The environment variable
 * references are kept verbatim and are never expanded, so the expected
 * values are independent of the environment of the analysis machine.
 */
#define LNK_TEST_CONSISTENT_TARGET_UTF8 \
	"%SystemRoot%\\system32\\cmd.exe"
#define LNK_TEST_CONSISTENT_ICON_UTF8 \
	"%SystemRoot%\\system32\\SHELL32.dll,12"

/* The divergent fixture stores different ANSI and UTF-16 representations.
 * The reader selects the UTF-16 representation; the ANSI text stays part of
 * the original record but is not the exposed value.
 */
#define LNK_TEST_DIVERGENT_TARGET_UNICODE_UTF8 \
	"C:\\UNICODE\\TARGET%WINDIR%"
#define LNK_TEST_DIVERGENT_ICON_UNICODE_UTF8 \
	"C:\\UNICODE\\ICON%APPDATA%"

/* The narrow representations stored alongside the UTF-16 ones in the
 * divergent fixture. They remain readable from the raw record and stay
 * attributed to their own target or icon data block.
 */
#define LNK_TEST_DIVERGENT_TARGET_ANSI_UTF8 \
	"C:\\ANSI\\TARGET%PATH%"
#define LNK_TEST_DIVERGENT_ICON_ANSI_UTF8 \
	"C:\\ANSI\\ICON%USERPROFILE%"

/* The ordinary icon location StringData section of the fifth fixture.
 */
#define LNK_TEST_ICON_STRING_DATA_UTF8 \
	"C:\\Program Files\\Application\\application.exe,0"

/* The distinct narrow (ANSI) records stored in the ansi-only fixture.
 * They are kept verbatim inside the original data block even though the
 * UTF-16 area is unterminated.
 */
#define LNK_TEST_ANSI_ONLY_TARGET_UTF8 \
	"C:\\ANSI\\FALLBACK\\TARGET%SystemRoot%"
#define LNK_TEST_ANSI_ONLY_ICON_UTF8 \
	"C:\\ANSI\\FALLBACK\\ICON%SystemRoot%"

/* Offsets and sizes inside the raw data returned by
 * liblnk_data_block_copy_data: 260 bytes narrow string followed by
 * 520 bytes UTF-16 string (the leading 4 byte signature is excluded from
 * the reported data size but still present in the copied buffer).
 */
#define LNK_TEST_STRINGS_DATA_BLOCK_ANSI_STRING_OFFSET 0
#define LNK_TEST_STRINGS_DATA_BLOCK_COPIED_DATA_SIZE \
	( 260 + 520 )

/* Creates a fixture path
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_make_path(
     const system_character_t *fixture_directory,
     const system_character_t *fixture_name,
     system_character_t *fixture_path,
     size_t fixture_path_size )
{
	static char *function = "lnk_test_environment_variables_make_path";
	size_t path_length    = 0;

	if( fixture_directory == NULL )
	{
		fprintf(
		 stderr,
		 "%s: invalid fixture directory.\n",
		 function );

		return( 0 );
	}
	if( fixture_name == NULL )
	{
		fprintf(
		 stderr,
		 "%s: invalid fixture name.\n",
		 function );

		return( 0 );
	}
	path_length = system_string_length(
	               fixture_directory );

	if( ( path_length + 2 ) >= fixture_path_size )
	{
		fprintf(
		 stderr,
		 "%s: invalid fixture path size value too small.\n",
		 function );

		return( 0 );
	}
	if( system_string_copy(
	     fixture_path,
	     fixture_directory,
	     path_length ) == NULL )
	{
		fprintf(
		 stderr,
		 "%s: unable to copy fixture directory.\n",
		 function );

		return( 0 );
	}
	if( ( path_length > 0 )
	 && ( fixture_path[ path_length - 1 ] != _SYSTEM_STRING( '\\' ) )
	 && ( fixture_path[ path_length - 1 ] != _SYSTEM_STRING( '/' ) ) )
	{
		fixture_path[ path_length++ ] = _SYSTEM_STRING( '/' );
		fixture_path[ path_length ] = 0;
	}
	if( system_string_copy(
	     &( fixture_path[ path_length ] ),
	     fixture_name,
	     fixture_path_size - path_length ) == NULL )
	{
		fprintf(
		 stderr,
		 "%s: unable to copy fixture name.\n",
		 function );

		return( 0 );
	}
	return( 1 );
}

#if !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 )

/* Retrieves the UTF-8 encoded string exposed by a strings data block
 * using a pair of getter functions
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_get_data_block_utf8(
     liblnk_data_block_t *data_block,
     int (*get_utf8_string_size_function)(
            liblnk_data_block_t *, size_t *, liblnk_error_t ** ),
     int (*get_utf8_string_function)(
            liblnk_data_block_t *, uint8_t *, size_t, liblnk_error_t ** ),
     uint8_t *utf8_string,
     size_t utf8_string_size,
     int expected_result )
{
	liblnk_error_t *error = NULL;
	size_t string_size   = 0;
	int result            = 0;

	result = get_utf8_string_size_function(
	          data_block,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 expected_result );

	if( expected_result != 1 )
	{
		return( 1 );
	}
	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "string_size",
	 (int) string_size,
	 0 );

	LNK_TEST_ASSERT_LESS_THAN_INT(
	 "string_size",
	 (int) string_size,
	 (int) utf8_string_size );

	result = get_utf8_string_function(
	          data_block,
	          utf8_string,
	          string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	return( 0 );
}

/* Retrieves the UTF-16 encoded string exposed by a strings data block
 * using a pair of getter functions
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_get_data_block_utf16(
     liblnk_data_block_t *data_block,
     int (*get_utf16_string_size_function)(
            liblnk_data_block_t *, size_t *, liblnk_error_t ** ),
     int (*get_utf16_string_function)(
            liblnk_data_block_t *, uint16_t *, size_t, liblnk_error_t ** ),
     uint16_t *utf16_string,
     size_t utf16_string_size,
     int expected_result )
{
	liblnk_error_t *error = NULL;
	size_t string_size   = 0;
	int result            = 0;

	result = get_utf16_string_size_function(
	          data_block,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 expected_result );

	if( expected_result != 1 )
	{
		return( 1 );
	}
	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "string_size",
	 (int) string_size,
	 0 );

	LNK_TEST_ASSERT_LESS_THAN_INT(
	 "string_size",
	 (int) string_size,
	 (int) utf16_string_size );

	result = get_utf16_string_function(
	          data_block,
	          utf16_string,
	          string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	return( 0 );
}

/* Retrieves the UTF-8 encoded string exposed by the file convenience
 * functions using a pair of getter functions
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_get_file_utf8(
     liblnk_file_t *file,
     int (*get_utf8_string_size_function)(
            liblnk_file_t *, size_t *, liblnk_error_t ** ),
     int (*get_utf8_string_function)(
            liblnk_file_t *, uint8_t *, size_t, liblnk_error_t ** ),
     uint8_t *utf8_string,
     size_t utf8_string_size,
     int expected_result )
{
	liblnk_error_t *error = NULL;
	size_t string_size   = 0;
	int result            = 0;

	result = get_utf8_string_size_function(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 expected_result );

	if( expected_result != 1 )
	{
		return( 1 );
	}
	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "string_size",
	 (int) string_size,
	 0 );

	LNK_TEST_ASSERT_LESS_THAN_INT(
	 "string_size",
	 (int) string_size,
	 (int) utf8_string_size );

	result = get_utf8_string_function(
	          file,
	          utf8_string,
	          string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	return( 0 );
}

/* Asserts that a failed getter produced an error whose backtrace contains
 * the expected fragment, then frees the error
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_assert_error_contains(
     liblnk_error_t **error,
     const char *expected_fragment )
{
	char error_backtrace[ 2048 ];
	int result = 0;

	LNK_TEST_ASSERT_IS_NOT_NULL(
	 "error",
	 *error );

	result = liblnk_error_backtrace_sprint(
	          *error,
	          error_backtrace,
	          sizeof( error_backtrace ) );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "result",
	 result,
	 0 );

	result = ( narrow_string_search_string(
	            error_backtrace,
	            expected_fragment,
	            sizeof( error_backtrace ) ) != NULL ) ? 1 : 0;

	LNK_TEST_ASSERT_EQUAL_INT(
	 "error_backtrace",
	 result,
	 1 );

	liblnk_error_free(
	 error );

	return( 1 );

on_error:
	if( ( error != NULL )
	 && ( *error != NULL ) )
	{
		liblnk_error_free(
		 error );
	}
	return( 0 );
}

/* Compares a NUL terminated UTF-16 string holding ASCII code units with a
 * narrow string
 * Returns 0 if equal, 1 if different
 */
int lnk_test_environment_variables_compare_utf16_ascii(
     const uint16_t *utf16_string,
     const char *ascii_string )
{
	size_t string_index = 0;

	while( ( utf16_string[ string_index ] != 0 )
	    && ( ascii_string[ string_index ] != 0 ) )
	{
		if( utf16_string[ string_index ]
		    != (uint16_t) ascii_string[ string_index ] )
		{
			return( 1 );
		}
		string_index += 1;
	}
	return( ( utf16_string[ string_index ]
	          != (uint16_t) ascii_string[ string_index ] ) ? 1 : 0 );
}

/* Finds a strings data block with a specific signature in an opened file
 * Returns 1 if found, 0 if not found or -1 on error
 */
int lnk_test_environment_variables_get_block(
     liblnk_file_t *file,
     uint32_t expected_signature,
     liblnk_data_block_t **data_block )
{
	liblnk_error_t *error        = NULL;
	int data_block_index         = 0;
	int number_of_data_blocks    = 0;
	int result                   = 0;

	result = liblnk_file_get_number_of_data_blocks(
	          file,
	          &number_of_data_blocks,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "number_of_data_blocks",
	 number_of_data_blocks,
	 0 );

	while( data_block_index < number_of_data_blocks )
	{
		uint32_t signature = 0;

		result = liblnk_file_get_data_block_by_index(
		          file,
		          data_block_index,
		          data_block,
		          &error );

		LNK_TEST_ASSERT_EQUAL_INT(
		 "result",
		 result,
		 1 );

		LNK_TEST_ASSERT_IS_NULL(
		 "error",
		 error );

		result = liblnk_data_block_get_signature(
		          *data_block,
		          &signature,
		          &error );

		LNK_TEST_ASSERT_EQUAL_INT(
		 "result",
		 result,
		 1 );

		LNK_TEST_ASSERT_IS_NULL(
		 "error",
		 error );

		if( signature == expected_signature )
		{
			return( 1 );
		}
		liblnk_data_block_free(
		 data_block,
		 &error );

		LNK_TEST_ASSERT_IS_NULL(
		 "error",
		 error );

		data_block_index += 1;
	}
	return( 0 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( ( data_block != NULL )
	 && ( *data_block != NULL ) )
	{
		liblnk_data_block_free(
		 data_block,
		 NULL );
	}
	return( -1 );
}

/* Opens a fixture file
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_open_fixture(
     const system_character_t *fixture_directory,
     const system_character_t *fixture_name,
     liblnk_file_t **file )
{
	liblnk_error_t *error           = NULL;
	system_character_t path_buffer[ 512 ];
	int result                      = 0;

	result = lnk_test_environment_variables_make_path(
	          fixture_directory,
	          fixture_name,
	          path_buffer,
	          sizeof( path_buffer ) / sizeof( system_character_t ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = liblnk_file_initialize(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NOT_NULL(
	 "file",
	 *file );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = liblnk_file_open(
	          *file,
	          path_buffer,
	          LIBLNK_OPEN_READ,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( ( file != NULL )
	 && ( *file != NULL ) )
	{
		liblnk_file_free(
		 file,
		 NULL );
	}
	return( 0 );
}

/* Tests a fixture where both representations are consistent
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_consistent(
     const system_character_t *fixture_directory )
{
	uint8_t target_utf8[ 512 ];
	uint8_t target_path_utf8[ 512 ];
	uint8_t icon_utf8[ 512 ];
	uint8_t icon_path_utf8[ 512 ];
	uint16_t target_utf16[ 256 ];
	uint16_t icon_utf16[ 256 ];
	liblnk_data_block_t *target_block = NULL;
	liblnk_data_block_t *icon_block   = NULL;
	liblnk_error_t *error             = NULL;
	liblnk_file_t *file               = NULL;
	size_t string_size                = 0;
	int result                        = 0;

	result = lnk_test_environment_variables_open_fixture(
	          fixture_directory,
	          _SYSTEM_STRING( LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_CONSISTENT ),
	          &file );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The target chain: the deprecated file convenience function and the
	 * EnvironmentVariableDataBlock must expose the same verbatim string.
	 */
	result = lnk_test_environment_variables_get_file_utf8(
	          file,
	          liblnk_file_get_utf8_environment_variables_location_size,
	          liblnk_file_get_utf8_environment_variables_location,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) target_utf8,
	          LNK_TEST_CONSISTENT_TARGET_UTF8,
	          sizeof( LNK_TEST_CONSISTENT_TARGET_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "target_utf8",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          &target_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_data_block_utf8(
	          target_block,
	          liblnk_strings_data_block_get_utf8_string_size,
	          liblnk_strings_data_block_get_utf8_string,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) target_utf8,
	          LNK_TEST_CONSISTENT_TARGET_UTF8,
	          sizeof( LNK_TEST_CONSISTENT_TARGET_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "target_block_utf8",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_data_block_utf8(
	          target_block,
	          liblnk_strings_data_block_get_utf8_path_string_size,
	          liblnk_strings_data_block_get_utf8_path_string,
	          target_path_utf8,
	          sizeof( target_path_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) target_path_utf8,
	          (char *) target_utf8,
	          narrow_string_length( (char *) target_utf8 ) + 1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "target_path_equals_string",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_data_block_utf16(
	          target_block,
	          liblnk_strings_data_block_get_utf16_string_size,
	          liblnk_strings_data_block_get_utf16_string,
	          target_utf16,
	          sizeof( target_utf16 ) / sizeof( uint16_t ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The UTF-16 value must contain the environment variable reference
	 * verbatim and not an expanded machine specific path.
	 */
	result = lnk_test_environment_variables_compare_utf16_ascii(
	          target_utf16,
	          LNK_TEST_CONSISTENT_TARGET_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "target_utf16_verbatim",
	 result,
	 0 );

	/* The icon chain keeps its own identity and its own value.
	 */
	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          &icon_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_data_block_utf8(
	          icon_block,
	          liblnk_strings_data_block_get_utf8_string_size,
	          liblnk_strings_data_block_get_utf8_string,
	          icon_utf8,
	          sizeof( icon_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) icon_utf8,
	          LNK_TEST_CONSISTENT_ICON_UTF8,
	          sizeof( LNK_TEST_CONSISTENT_ICON_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "icon_utf8",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_data_block_utf8(
	          icon_block,
	          liblnk_strings_data_block_get_utf8_path_string_size,
	          liblnk_strings_data_block_get_utf8_path_string,
	          icon_path_utf8,
	          sizeof( icon_path_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) icon_path_utf8,
	          (char *) icon_utf8,
	          narrow_string_length( (char *) icon_utf8 ) + 1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "icon_path_equals_string",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_data_block_utf16(
	          icon_block,
	          liblnk_strings_data_block_get_utf16_string_size,
	          liblnk_strings_data_block_get_utf16_string,
	          icon_utf16,
	          sizeof( icon_utf16 ) / sizeof( uint16_t ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_compare_utf16_ascii(
	          icon_utf16,
	          LNK_TEST_CONSISTENT_ICON_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "icon_utf16_verbatim",
	 result,
	 0 );

	/* The target and icon records must not be confused with each other.
	 */
	result = narrow_string_compare(
	          (char *) target_utf8,
	          (char *) icon_utf8,
	          sizeof( target_utf8 ) );

	LNK_TEST_ASSERT_NOT_EQUAL_INT(
	 "target_differs_from_icon",
	 result,
	 0 );

	/* The ordinary path accessors have no value in this fixture.
	 */
	string_size = 0;

	result = liblnk_file_get_utf8_local_path_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = liblnk_file_close(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = liblnk_file_free(
	          &file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_data_block_free(
	 &target_block,
	 NULL );

	liblnk_data_block_free(
	 &icon_block,
	 NULL );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( target_block != NULL )
	{
		liblnk_data_block_free(
		 &target_block,
		 NULL );
	}
	if( icon_block != NULL )
	{
		liblnk_data_block_free(
		 &icon_block,
		 NULL );
	}
	if( file != NULL )
	{
		liblnk_file_close(
		 file,
		 NULL );
		liblnk_file_free(
		 &file,
		 NULL );
	}
	return( 0 );
}

/* Asserts that the narrow string area of a strings data block keeps the
 * expected verbatim text and that the block keeps its record signature.
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_assert_ansi_record(
     liblnk_data_block_t *data_block,
     uint32_t expected_signature,
     const char *expected_ansi_string )
{
	uint8_t raw_data[ LNK_TEST_STRINGS_DATA_BLOCK_COPIED_DATA_SIZE ];
	liblnk_error_t *error = NULL;
	size_t data_size      = 0;
	uint32_t signature    = 0;
	int result            = 0;

	result = liblnk_data_block_get_data_size(
	          data_block,
	          &data_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_EQUAL_SIZE(
	 "data_size",
	 data_size,
	 (size_t) LNK_TEST_STRINGS_DATA_BLOCK_COPIED_DATA_SIZE );

	result = liblnk_data_block_copy_data(
	          data_block,
	          raw_data,
	          data_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = liblnk_data_block_get_signature(
	          data_block,
	          &signature,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_EQUAL_UINT32(
	 "signature",
	 signature,
	 expected_signature );

	result = narrow_string_compare(
	          (char *) &(
	           raw_data[ LNK_TEST_STRINGS_DATA_BLOCK_ANSI_STRING_OFFSET ] ),
	          expected_ansi_string,
	          narrow_string_length( expected_ansi_string ) + 1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "ansi_record",
	 result,
	 0 );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	return( 0 );
}

/* Tests a fixture where the ANSI and UTF-16 representations disagree
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_divergent(
     const system_character_t *fixture_directory )
{
	uint8_t target_utf8[ 512 ];
	uint8_t icon_utf8[ 512 ];
	liblnk_data_block_t *target_block = NULL;
	liblnk_data_block_t *icon_block   = NULL;
	liblnk_error_t *error             = NULL;
	liblnk_file_t *file               = NULL;
	int result                        = 0;

	result = lnk_test_environment_variables_open_fixture(
	          fixture_directory,
	          _SYSTEM_STRING( LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_DIVERGENT ),
	          &file );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          &target_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The interface supports the value and selects the UTF-16 record.
	 */
	result = lnk_test_environment_variables_get_data_block_utf8(
	          target_block,
	          liblnk_strings_data_block_get_utf8_string_size,
	          liblnk_strings_data_block_get_utf8_string,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) target_utf8,
	          LNK_TEST_DIVERGENT_TARGET_UNICODE_UTF8,
	          sizeof( LNK_TEST_DIVERGENT_TARGET_UNICODE_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "target_uses_utf16_representation",
	 result,
	 0 );

	/* The file convenience function exposes the same selection.
	 */
	result = lnk_test_environment_variables_get_file_utf8(
	          file,
	          liblnk_file_get_utf8_environment_variables_location_size,
	          liblnk_file_get_utf8_environment_variables_location,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) target_utf8,
	          LNK_TEST_DIVERGENT_TARGET_UNICODE_UTF8,
	          sizeof( LNK_TEST_DIVERGENT_TARGET_UNICODE_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "file_target_uses_utf16_representation",
	 result,
	 0 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          &icon_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_data_block_utf8(
	          icon_block,
	          liblnk_strings_data_block_get_utf8_string_size,
	          liblnk_strings_data_block_get_utf8_string,
	          icon_utf8,
	          sizeof( icon_utf8 ),
	 1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) icon_utf8,
	          LNK_TEST_DIVERGENT_ICON_UNICODE_UTF8,
	          sizeof( LNK_TEST_DIVERGENT_ICON_UNICODE_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "icon_uses_utf16_representation",
	 result,
	 0 );

	/* Each readable value stays attributed to its own record category.
	 */
	result = narrow_string_compare(
	          (char *) target_utf8,
	          (char *) icon_utf8,
	          sizeof( target_utf8 ) );

	LNK_TEST_ASSERT_NOT_EQUAL_INT(
	 "target_differs_from_icon",
	 result,
	 0 );

	/* When the two representations disagree the narrow text is still
	 * readable in the original record and keeps its own meaning.
	 */
	result = lnk_test_environment_variables_assert_ansi_record(
	          target_block,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          LNK_TEST_DIVERGENT_TARGET_ANSI_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_assert_ansi_record(
	          icon_block,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          LNK_TEST_DIVERGENT_ICON_ANSI_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = liblnk_file_close(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_file_free(
	 &file,
	 NULL );

	liblnk_data_block_free(
	 &target_block,
	 NULL );

	liblnk_data_block_free(
	 &icon_block,
	 NULL );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( target_block != NULL )
	{
		liblnk_data_block_free(
		 &target_block,
		 NULL );
	}
	if( icon_block != NULL )
	{
		liblnk_data_block_free(
		 &icon_block,
		 NULL );
	}
	if( file != NULL )
	{
		liblnk_file_close(
		 file,
		 NULL );
		liblnk_file_free(
		 &file,
		 NULL );
	}
	return( 0 );
}

/* Tests a fixture where only the ANSI representation is terminated
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_ansi_only(
     const system_character_t *fixture_directory )
{
	uint8_t target_utf8[ 512 ];
	liblnk_data_block_t *target_block = NULL;
	liblnk_data_block_t *icon_block   = NULL;
	liblnk_error_t *error             = NULL;
	liblnk_file_t *file               = NULL;
	size_t string_size                = 0;
	int result                        = 0;

	result = lnk_test_environment_variables_open_fixture(
	          fixture_directory,
	          _SYSTEM_STRING( LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_ANSI_ONLY ),
	          &file );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          &target_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          &icon_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The interface still supports a value for the target chain while the
	 * UTF-16 area is unterminated.
	 */
	result = lnk_test_environment_variables_get_data_block_utf8(
	          target_block,
	          liblnk_strings_data_block_get_utf8_path_string_size,
	          liblnk_strings_data_block_get_utf8_path_string,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_file_utf8(
	          file,
	          liblnk_file_get_utf8_environment_variables_location_size,
	          liblnk_file_get_utf8_environment_variables_location,
	          target_utf8,
	          sizeof( target_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The readable narrow text remains part of the original target record
	 * and keeps its environment variable meaning.
	 */
	result = lnk_test_environment_variables_assert_ansi_record(
	          target_block,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          LNK_TEST_ANSI_ONLY_TARGET_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The icon record keeps its own category and its own narrow text.
	 */
	result = lnk_test_environment_variables_assert_ansi_record(
	          icon_block,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          LNK_TEST_ANSI_ONLY_ICON_UTF8 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The ordinary path access semantics do not change: local path stays
	 * unavailable for this fixture.
	 */
	string_size = 0;

	result = liblnk_file_get_utf8_local_path_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_data_block_free(
	 &target_block,
	 NULL );

	liblnk_data_block_free(
	 &icon_block,
	 NULL );

	result = liblnk_file_close(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_file_free(
	 &file,
	 NULL );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( target_block != NULL )
	{
		liblnk_data_block_free(
		 &target_block,
		 NULL );
	}
	if( icon_block != NULL )
	{
		liblnk_data_block_free(
		 &icon_block,
		 NULL );
	}
	if( file != NULL )
	{
		liblnk_file_close(
		 file,
		 NULL );
		liblnk_file_free(
		 &file,
		 NULL );
	}
	return( 0 );
}

/* Tests a fixture where neither representation is terminated
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_unterminated(
     const system_character_t *fixture_directory )
{
	liblnk_data_block_t *target_block = NULL;
	liblnk_data_block_t *icon_block   = NULL;
	liblnk_error_t *error             = NULL;
	liblnk_file_t *file               = NULL;
	size_t string_size                = 0;
	int result                        = 0;

	result = lnk_test_environment_variables_open_fixture(
	          fixture_directory,
	          _SYSTEM_STRING(
	           LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_UNTERMINATED ),
	          &file );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The file itself opens, but the string getters report the value as
	 * unavailable instead of failing the whole read.
	 */
	result = liblnk_file_get_utf8_environment_variables_location_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 -1 );

	/* The error originates from the missing value chain, not from an
	 * unsupported signature.
	 */
	result = lnk_test_environment_variables_assert_error_contains(
	          &error,
	          "unable to retrieve UTF-8 string size" );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The blocks are still present and keep their record identity.
	 */
	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ENVIRONMENT_VARIABLES_LOCATION,
	          &target_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = lnk_test_environment_variables_get_block(
	          file,
	          LIBLNK_DATA_BLOCK_SIGNATURE_ICON_LOCATION,
	          &icon_block );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The error comes from the missing value, not from an unsupported
	 * signature: the same getters fail on both record categories.
	 */
	error = NULL;

	result = liblnk_strings_data_block_get_utf8_string_size(
	          target_block,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 -1 );

	result = lnk_test_environment_variables_assert_error_contains(
	          &error,
	          "unable to retrieve UTF-8 string size" );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	error = NULL;

	result = liblnk_strings_data_block_get_utf8_path_string_size(
	          icon_block,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 -1 );

	result = lnk_test_environment_variables_assert_error_contains(
	          &error,
	          "unable to retrieve UTF-8 string size" );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* A getter applied to an unsupported signature reports a distinct
	 * error source, proving the two failure modes are separable.
	 */
	{
		uint32_t original_signature = 0;

		result = liblnk_data_block_get_signature(
		          target_block,
		          &original_signature,
		          &error );

		LNK_TEST_ASSERT_EQUAL_INT(
		 "result",
		 result,
		 1 );

		LNK_TEST_ASSERT_IS_NULL(
		 "error",
		 error );

		( (liblnk_internal_data_block_t *) target_block )->signature =
		 LIBLNK_DATA_BLOCK_SIGNATURE_DISTRIBUTED_LINK_TRACKER_PROPERTIES;

		error = NULL;

		result = liblnk_strings_data_block_get_utf8_string_size(
		          target_block,
		          &string_size,
		          &error );

		LNK_TEST_ASSERT_EQUAL_INT(
		 "result",
		 result,
		 -1 );

		result = lnk_test_environment_variables_assert_error_contains(
		          &error,
		          "unsupported signature" );

		LNK_TEST_ASSERT_EQUAL_INT(
		 "result",
		 result,
		 1 );

		( (liblnk_internal_data_block_t *) target_block )->signature =
		 original_signature;
	}

	/* The ordinary path accessors remain untouched and simply report the
	 * value as unavailable.
	 */
	result = liblnk_file_get_utf8_local_path_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_data_block_free(
	 &target_block,
	 NULL );

	liblnk_data_block_free(
	 &icon_block,
	 NULL );

	result = liblnk_file_close(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_file_free(
	 &file,
	 NULL );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( target_block != NULL )
	{
		liblnk_data_block_free(
		 &target_block,
		 NULL );
	}
	if( icon_block != NULL )
	{
		liblnk_data_block_free(
		 &icon_block,
		 NULL );
	}
	if( file != NULL )
	{
		liblnk_file_close(
		 file,
		 NULL );
		liblnk_file_free(
		 &file,
		 NULL );
	}
	return( 0 );
}

/* Tests a fixture containing an ordinary icon location StringData section
 * Returns 1 if successful or 0 if not
 */
int lnk_test_environment_variables_icon_string_data(
     const system_character_t *fixture_directory )
{
	uint8_t icon_utf8[ 512 ];
	uint16_t icon_utf16[ 256 ];
	liblnk_error_t *error = NULL;
	liblnk_file_t *file   = NULL;
	size_t string_size    = 0;
	int result            = 0;

	result = lnk_test_environment_variables_open_fixture(
	          fixture_directory,
	          _SYSTEM_STRING(
	           LNK_TEST_ENVIRONMENT_VARIABLES_FIXTURE_ICON_STRING_DATA ),
	          &file );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	/* The ordinary icon location access path keeps its established
	 * semantics.
	 */
	result = liblnk_file_get_utf8_icon_location_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	LNK_TEST_ASSERT_GREATER_THAN_INT(
	 "string_size",
	 (int) string_size,
	 0 );

	result = liblnk_file_get_utf8_icon_location(
	          file,
	          icon_utf8,
	          string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = narrow_string_compare(
	          (char *) icon_utf8,
	          LNK_TEST_ICON_STRING_DATA_UTF8,
	          sizeof( LNK_TEST_ICON_STRING_DATA_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "icon_utf8",
	 result,
	 0 );

	string_size = 0;

	result = liblnk_file_get_utf16_icon_location_size(
	          file,
	          &string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	result = liblnk_file_get_utf16_icon_location(
	          file,
	          icon_utf16,
	          string_size,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	/* The environment variables location chain is independent and still
	 * available in the same file.
	 */
	result = lnk_test_environment_variables_get_file_utf8(
	          file,
	          liblnk_file_get_utf8_environment_variables_location_size,
	          liblnk_file_get_utf8_environment_variables_location,
	          icon_utf8,
	          sizeof( icon_utf8 ),
	          1 );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 1 );

	result = narrow_string_compare(
	          (char *) icon_utf8,
	          LNK_TEST_CONSISTENT_TARGET_UTF8,
	          sizeof( LNK_TEST_CONSISTENT_TARGET_UTF8 ) );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "environment_variables_location",
	 result,
	 0 );

	result = liblnk_file_close(
	          file,
	          &error );

	LNK_TEST_ASSERT_EQUAL_INT(
	 "result",
	 result,
	 0 );

	LNK_TEST_ASSERT_IS_NULL(
	 "error",
	 error );

	liblnk_file_free(
	 &file,
	 NULL );

	return( 1 );

on_error:
	if( error != NULL )
	{
		liblnk_error_free(
		 &error );
	}
	if( file != NULL )
	{
		liblnk_file_close(
		 file,
		 NULL );
		liblnk_file_free(
		 &file,
		 NULL );
	}
	return( 0 );
}

#endif /* !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 ) */

/* The main program
 */
#if defined( HAVE_WIDE_SYSTEM_CHARACTER )
int wmain(
     int argc,
     wchar_t * const argv[] )
#else
int main(
     int argc,
     char * const argv[] )
#endif
{
	system_character_t *fixture_directory = NULL;

	LNK_TEST_UNREFERENCED_PARAMETER( argc )
	LNK_TEST_UNREFERENCED_PARAMETER( argv )

	if( argc > 1 )
	{
		fixture_directory = argv[ 1 ];
	}

#if !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 )

	if( fixture_directory == NULL )
	{
		fprintf(
		 stderr,
		 "Usage: lnk_test_environment_variables FIXTURE_DIRECTORY.\n" );

		return( EXIT_FAILURE );
	}
	LNK_TEST_RUN_WITH_ARGS(
	 "lnk_test_environment_variables_consistent",
	 lnk_test_environment_variables_consistent,
	 fixture_directory );

	LNK_TEST_RUN_WITH_ARGS(
	 "lnk_test_environment_variables_divergent",
	 lnk_test_environment_variables_divergent,
	 fixture_directory );

	LNK_TEST_RUN_WITH_ARGS(
	 "lnk_test_environment_variables_ansi_only",
	 lnk_test_environment_variables_ansi_only,
	 fixture_directory );

	LNK_TEST_RUN_WITH_ARGS(
	 "lnk_test_environment_variables_unterminated",
	 lnk_test_environment_variables_unterminated,
	 fixture_directory );

	LNK_TEST_RUN_WITH_ARGS(
	 "lnk_test_environment_variables_icon_string_data",
	 lnk_test_environment_variables_icon_string_data,
	 fixture_directory );

#endif /* !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 ) */

	return( EXIT_SUCCESS );

#if !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 )

on_error:
	return( EXIT_FAILURE );

#endif /* !defined( __BORLANDC__ ) || ( __BORLANDC__ >= 0x0560 ) */
}

#if defined( __clang__ )
#pragma clang diagnostic pop
#elif defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif
