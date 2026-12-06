// SPDX-License-Identifier: proprietary
// manual_resolver — resolve module handles and exported procs WITHOUT importing
// kernel32's LoadLibrary / GetModuleHandle / GetProcAddress. The amphs DLL is
// manual-mapped into CS2; by resolving everything via PEB walks and PE export
// table parsing, zero of these three symbols need to appear in amphs.dll's
// import directory, so VAC's PE-scan over the module can't pivot off them.
//
// Rationale: every DLL this project touches at runtime (winmm, mfplat,
// mfreadwrite, shlwapi, xaudio2_9, steam_api64, client/engine2/..., ntdll,
// tier0) is ALREADY loaded in the CS2 process. We never need to actually load
// anything from disk — only find what's loaded and locate exports.
//
// Thread-safety: all operations are read-only against the loader data. The
// loader protects InLoadOrderModuleList under the loader lock during changes,
// but a plain walk after init-time is race-free in practice (we're not racing
// against another concurrent LoadLibrary — CS2 does few of those post-init).
// For hot paths we also cache resolved handles.
//
// Why header-only: inlines into each caller, zero footprint growth per site,
// and keeps the single `#include <ntddk.h>-style walk` in one place.

#pragma once

// pch.hpp already pulls phnt_windows.h + phnt.h (full NT structs: PEB,
// PEB_LDR_DATA, UNICODE_STRING, LDR_DATA_TABLE_ENTRY with BaseDllName, plus
// Windows.h for IMAGE_* types). Do NOT include winternl.h here — its truncated
// definitions collide with phnt's full ones.
#include <cstdint>
#include <cstring>
#include <string_view>

namespace manual_resolver {

    namespace detail {

        // ASCII tolower, locale-independent (loader names are plain ASCII).
        [[nodiscard]] inline char to_lower_ascii( char c ) noexcept
        {
            return ( c >= 'A' && c <= 'Z' ) ? static_cast<char>( c + 32 ) : c;
        }

        [[nodiscard]] inline wchar_t to_lower_ascii_w( wchar_t c ) noexcept
        {
            return ( c >= L'A' && c <= L'Z' ) ? static_cast<wchar_t>( c + 32 ) : c;
        }

        // Case-insensitive compare of a loader UNICODE_STRING buffer vs a
        // narrow (ASCII) target. UNICODE_STRING::Length is in BYTES.
        [[nodiscard]] inline bool unicode_eq_ascii( const UNICODE_STRING& us, std::string_view target ) noexcept
        {
            const auto chars = us.Length / sizeof( wchar_t );
            if ( chars != target.size( ) ) return false;
            for ( std::size_t i = 0; i < chars; ++i ) {
                if ( to_lower_ascii_w( us.Buffer[ i ] ) != to_lower_ascii( target[ i ] ) ) return false;
            }
            return true;
        }

        [[nodiscard]] inline bool unicode_eq_wide( const UNICODE_STRING& us, const wchar_t* target, std::size_t len ) noexcept
        {
            const auto chars = us.Length / sizeof( wchar_t );
            if ( chars != len ) return false;
            for ( std::size_t i = 0; i < chars; ++i ) {
                if ( to_lower_ascii_w( us.Buffer[ i ] ) != to_lower_ascii_w( target[ i ] ) ) return false;
            }
            return true;
        }

        [[nodiscard]] inline std::size_t wcslen_safe( const wchar_t* s ) noexcept
        {
            std::size_t n = 0;
            while ( s[ n ] ) ++n;
            return n;
        }

    } // namespace detail

    // Returns the current process's EXE module base (HMODULE equivalent of
    // GetModuleHandleA(nullptr)). PEB->ImageBaseAddress is the EXE image base.
    [[nodiscard]] inline HMODULE get_exe_module( ) noexcept
    {
        const auto peb = reinterpret_cast<PEB*>( __readgsqword( 0x60 ) );
        return peb ? reinterpret_cast<HMODULE>( peb->ImageBaseAddress ) : nullptr;
    }

    // Walk the current process's PEB loader list, looking for a module whose
    // BaseDllName matches `name` case-insensitively (e.g. "client.dll").
    // Returns the module's DllBase as HMODULE, or nullptr if not loaded.
    [[nodiscard]] inline HMODULE get_module( std::string_view name ) noexcept
    {
        const auto peb = reinterpret_cast<PEB*>( __readgsqword( 0x60 ) );
        if ( !peb || !peb->Ldr ) return nullptr;

        const auto head = &peb->Ldr->InMemoryOrderModuleList;
        for ( auto cur = head->Flink; cur != head; cur = cur->Flink ) {
            // Entry starts one LIST_ENTRY before InMemoryOrderLinks (which is
            // the second field of LDR_DATA_TABLE_ENTRY).
            const auto entry = CONTAINING_RECORD( cur, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
            if ( detail::unicode_eq_ascii( entry->BaseDllName, name ) )
                return reinterpret_cast<HMODULE>( entry->DllBase );
        }
        return nullptr;
    }

    [[nodiscard]] inline HMODULE get_module( const wchar_t* name ) noexcept
    {
        if ( !name ) return nullptr;
        const auto len = detail::wcslen_safe( name );
        const auto peb = reinterpret_cast<PEB*>( __readgsqword( 0x60 ) );
        if ( !peb || !peb->Ldr ) return nullptr;

        const auto head = &peb->Ldr->InMemoryOrderModuleList;
        for ( auto cur = head->Flink; cur != head; cur = cur->Flink ) {
            const auto entry = CONTAINING_RECORD( cur, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
            if ( detail::unicode_eq_wide( entry->BaseDllName, name, len ) )
                return reinterpret_cast<HMODULE>( entry->DllBase );
        }
        return nullptr;
    }

    // Walk a module's PE export directory, looking for a function whose name
    // (or ordinal) matches `name`. Returns the resolved address, or nullptr
    // on miss. Handles forwarded exports by returning nullptr (caller should
    // resolve the forward target manually if needed — forwards are rare on
    // the DLLs we touch).
    [[nodiscard]] inline FARPROC get_proc( HMODULE mod, std::string_view name ) noexcept
    {
        if ( !mod ) return nullptr;
        const auto base = reinterpret_cast<std::uint8_t*>( mod );

        const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>( base );
        if ( dos->e_magic != IMAGE_DOS_SIGNATURE ) return nullptr;

        const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>( base + dos->e_lfanew );
        if ( nt->Signature != IMAGE_NT_SIGNATURE ) return nullptr;

        const auto& dir = nt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_EXPORT ];
        if ( !dir.VirtualAddress || !dir.Size ) return nullptr;

        const auto exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>( base + dir.VirtualAddress );
        const auto names    = reinterpret_cast<DWORD*>( base + exp->AddressOfNames );
        const auto ordinals = reinterpret_cast<WORD*> ( base + exp->AddressOfNameOrdinals );
        const auto funcs    = reinterpret_cast<DWORD*>( base + exp->AddressOfFunctions );

        // Binary search would be nicer (names are sorted), but linear is fine
        // for export tables of 100-5000 entries and keeps code tiny.
        for ( DWORD i = 0; i < exp->NumberOfNames; ++i ) {
            const auto cand = reinterpret_cast<const char*>( base + names[ i ] );
            // bounded strcmp to avoid overrunning if cand is malformed.
            std::size_t j = 0;
            while ( j < name.size( ) && cand[ j ] == name[ j ] ) ++j;
            if ( j == name.size( ) && cand[ j ] == '\0' ) {
                const auto rva = funcs[ ordinals[ i ] ];
                if ( !rva ) return nullptr;
                // Forward export detection: RVA falls inside the export dir.
                if ( rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size ) {
                    // Forward string lives at base + rva; we don't follow it.
                    return nullptr;
                }
                return reinterpret_cast<FARPROC>( base + rva );
            }
        }
        return nullptr;
    }

    // Finds the loaded module whose [DllBase, DllBase + SizeOfImage) contains
    // `address`. Equivalent to GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_
    // FROM_ADDRESS, address, &out). Returns nullptr if no module owns it.
    [[nodiscard]] inline HMODULE find_module_containing( const void* address ) noexcept
    {
        if ( !address ) return nullptr;
        const auto peb = reinterpret_cast<PEB*>( __readgsqword( 0x60 ) );
        if ( !peb || !peb->Ldr ) return nullptr;

        const auto addr = reinterpret_cast<std::uintptr_t>( address );
        const auto head = &peb->Ldr->InMemoryOrderModuleList;
        for ( auto cur = head->Flink; cur != head; cur = cur->Flink ) {
            const auto entry = CONTAINING_RECORD( cur, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
            const auto base = reinterpret_cast<std::uintptr_t>( entry->DllBase );
            if ( addr >= base && addr < base + entry->SizeOfImage )
                return reinterpret_cast<HMODULE>( entry->DllBase );
        }
        return nullptr;
    }

    // Writes the FullDllName of `mod` into `buf` (null-terminated, UTF-16).
    // Returns characters written (excluding NUL), or 0 on failure / unknown
    // module. Equivalent to GetModuleFileNameW without touching kernel32.
    inline std::size_t module_file_name( HMODULE mod, wchar_t* buf, std::size_t buf_chars ) noexcept
    {
        if ( !mod || !buf || buf_chars == 0 ) return 0;
        const auto peb = reinterpret_cast<PEB*>( __readgsqword( 0x60 ) );
        if ( !peb || !peb->Ldr ) return 0;

        const auto head = &peb->Ldr->InMemoryOrderModuleList;
        for ( auto cur = head->Flink; cur != head; cur = cur->Flink ) {
            const auto entry = CONTAINING_RECORD( cur, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
            if ( entry->DllBase != mod ) continue;

            const auto src_chars = entry->FullDllName.Length / sizeof( wchar_t );
            const auto copy = ( src_chars + 1 < buf_chars ) ? src_chars : ( buf_chars - 1 );
            for ( std::size_t i = 0; i < copy; ++i ) buf[ i ] = entry->FullDllName.Buffer[ i ];
            buf[ copy ] = L'\0';
            return copy;
        }
        return 0;
    }

    // ASCII variant: copies the FullDllName into `buf`. Non-ASCII chars are
    // approximated to '?' (filesystem paths on Steam/CS2 are ASCII in practice).
    inline std::size_t module_file_name_ascii( HMODULE mod, char* buf, std::size_t buf_bytes ) noexcept
    {
        wchar_t tmp[ 1024 ];
        const auto n = module_file_name( mod, tmp, sizeof( tmp ) / sizeof( wchar_t ) );
        if ( !n || !buf || buf_bytes == 0 ) return 0;
        const auto copy = ( n + 1 < buf_bytes ) ? n : ( buf_bytes - 1 );
        for ( std::size_t i = 0; i < copy; ++i ) {
            const auto c = tmp[ i ];
            buf[ i ] = ( c <= 0x7F ) ? static_cast<char>( c ) : '?';
        }
        buf[ copy ] = '\0';
        return copy;
    }

    // Ordinal lookup. PE exports index: ordinal = AddressOfFunctions[ordinal - exp->Base].
    [[nodiscard]] inline FARPROC get_proc_ordinal( HMODULE mod, std::uint16_t ordinal ) noexcept
    {
        if ( !mod ) return nullptr;
        const auto base = reinterpret_cast<std::uint8_t*>( mod );

        const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>( base );
        if ( dos->e_magic != IMAGE_DOS_SIGNATURE ) return nullptr;

        const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>( base + dos->e_lfanew );
        if ( nt->Signature != IMAGE_NT_SIGNATURE ) return nullptr;

        const auto& dir = nt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_EXPORT ];
        if ( !dir.VirtualAddress || !dir.Size ) return nullptr;

        const auto exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>( base + dir.VirtualAddress );
        if ( ordinal < exp->Base ) return nullptr;
        const auto idx = ordinal - exp->Base;
        if ( static_cast<DWORD>( idx ) >= exp->NumberOfFunctions ) return nullptr;

        const auto funcs = reinterpret_cast<DWORD*>( base + exp->AddressOfFunctions );
        const auto rva = funcs[ idx ];
        if ( !rva ) return nullptr;
        if ( rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size ) return nullptr;
        return reinterpret_cast<FARPROC>( base + rva );
    }

    // Convenience: resolve both in one call, typed.
    template < typename Fn >
    [[nodiscard]] inline Fn get_proc_as( HMODULE mod, std::string_view name ) noexcept
    {
        return reinterpret_cast<Fn>( get_proc( mod, name ) );
    }

    // Call this ONCE before using the resolver if the caller wants ntdll's
    // LdrLoadDll resolved for the (rare) case a target DLL is NOT already
    // loaded in the process. ntdll is always present in every process, so
    // this always succeeds; stores the pointer in a static for later use by
    // ensure_loaded(). Thread-safe via first-call initialization (writes
    // once, reads thereafter are naturally atomic on 64-bit).
    using LdrLoadDll_fn = long ( __stdcall* )( const wchar_t*, unsigned long*, UNICODE_STRING*, void** );

    [[nodiscard]] inline LdrLoadDll_fn& ldr_load_dll_slot( ) noexcept
    {
        static LdrLoadDll_fn fn = nullptr;
        if ( !fn ) {
            const auto ntdll = get_module( "ntdll.dll" );
            fn = reinterpret_cast<LdrLoadDll_fn>( get_proc( ntdll, "LdrLoadDll" ) );
        }
        return fn;
    }

    // Make sure `name` is loaded; returns handle (loads it via LdrLoadDll if
    // not already present). Used by rain_audio for xaudio2_9 which may not be
    // in the CS2 process by default on some SKUs. Zero kernel32 imports —
    // routed through ntdll's LdrLoadDll.
    [[nodiscard]] inline HMODULE ensure_loaded( const wchar_t* name ) noexcept
    {
        if ( const auto h = get_module( name ) ) return h;
        const auto ldr = ldr_load_dll_slot( );
        if ( !ldr ) return nullptr;

        // Build UNICODE_STRING for the DLL name.
        UNICODE_STRING us{};
        const auto len = detail::wcslen_safe( name );
        us.Length        = static_cast<USHORT>( len * sizeof( wchar_t ) );
        us.MaximumLength = static_cast<USHORT>( ( len + 1 ) * sizeof( wchar_t ) );
        us.Buffer        = const_cast<wchar_t*>( name );

        void* handle = nullptr;
        if ( ldr( nullptr, nullptr, &us, &handle ) < 0 ) return nullptr;
        return reinterpret_cast<HMODULE>( handle );
    }

} // namespace manual_resolver
