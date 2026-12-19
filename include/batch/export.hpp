#ifndef BATCH_EXPORT_HPP
#define BATCH_EXPORT_HPP

// DLL
#if defined(_WIN32)
#if defined(BATCH_DIFF_EXPORTS)
#define BATCH_DIFF_API __declspec(dllexport)
#else
#define BATCH_DIFF_API __declspec(dllimport)
#endif
#if defined(BATCH_CORE_EXPORTS)
#define BATCH_CORE_API __declspec(dllexport)
#else
#define BATCH_CORE_API __declspec(dllimport)
#endif
#if defined(BATCH_WA_EXPORTS)
#define BATCH_WA_API __declspec(dllexport)
#else
#define BATCH_WA_API __declspec(dllimport)
#endif
#else
#define BATCH_DIFF_API
#define BATCH_CORE_API
#define BATCH_WA_API
#endif

#endif // BATCH_EXPORT_HPP
