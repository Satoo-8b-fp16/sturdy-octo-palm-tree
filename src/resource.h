#pragma once

#define IDD_CONFIG              101
#define IDC_RESET               1001
#define IDR_SMUDGE              2001
#define IDR_REAL_SCREEN         2002
#define IDR_REAL_REFLECTION     2003
#define IDR_VECTOR_SCREEN       2004
#define IDR_VECTOR_REFLECTION   2005

// Dynamically created controls use ids from IDC_PARAM_BASE upwards.
#define IDC_PARAM_BASE          3000

#ifndef IDC_STATIC
#define IDC_STATIC              -1
#endif
