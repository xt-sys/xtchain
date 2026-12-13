/**
 * PROJECT:     XTchain
 * LICENSE:     See COPYING.md in the top level directory
 * FILE:        tools/xtcspecc.c
 * DESCRIPTION: SPEC Compiler
 * DEVELOPERS:  Timo Kreuzer <timo.kreuzer@reactos.org>
 *              Mark Jansen <mark.jansen@reactos.org>
 *              Amine Khaldi <amine.khaldi@reactos.org>
 *              Thomas Faber <thomas.faber@reactos.org>
 *              Cameron Gutman <cgutman@reactos.org>
 *              Jerome Gardou <jerome.gardou@reactos.org>
 *              Rafal Kupiec <belliash@codingworkshop.eu.org>
 */

#include "xtchain.h"


#define XTCSPECC_VERSION "1.3"
#define MAX_ARGUMENTS 30

typedef struct _STRING
{
    const char *buf;
    int len;
} STRING, *PSTRING;

typedef struct
{
    STRING strName;
    STRING strTarget;
    STRING strVimg;
    int nCallingConvention;
    int nOrdinal;
    int nStackBytes;
    int nArgCount;
    int anArgs[MAX_ARGUMENTS];
    unsigned int uFlags;
    int nNumber;
    unsigned nStartVersion;
    unsigned nEndVersion;
    int bVersionIncluded;
} EXPORT;

typedef struct
{
    STRING strName;
    unsigned *anExports;
    unsigned cMaxExports;
    unsigned cExports;
} VMODULE, *PVMODULE;

enum _ARCH
{
    ARCH_X86,
    ARCH_AMD64,
    ARCH_ARM,
    ARCH_ARM64
};

typedef int (*PFNOUTLINE)(FILE *, EXPORT *);
int gbImportLib = 0;
int gbNotPrivateNoWarn = 0;
int gbTracing = 0;
int giArch = ARCH_X86;
char *pszArchString;
char *pszArchString2;
char *pszExecName;
char *pszSourceFileName = NULL;
char *pszDllName = NULL;
char *gpszUnderscore = "";
int gbDebug;
unsigned guOsVersion = 0x502;

#define DbgPrint(...) ((void)(!gbDebug || fprintf(stderr, __VA_ARGS__)))

enum
{
    FL_PRIVATE = 1,
    FL_STUB = 2,
    FL_NONAME = 4,
    FL_ORDINAL = 8,
    FL_NORELAY = 16,
    FL_RET64 = 32,
    FL_REGISTER = 64,
};

enum
{
    CCONV_STDCALL,
    CCONV_CDECL,
    CCONV_FASTCALL,
    CCONV_THISCALL,
    CCONV_EXTERN,
    CCONV_STUB,
};

enum
{
    ARG_LONG,
    ARG_PTR,
    ARG_STR,
    ARG_WSTR,
    ARG_DBL,
    ARG_INT64,
    ARG_INT128,
    ARG_FLOAT
};

const char* astrCallingConventions[] =
{
    "STDCALL",
    "CDECL",
    "FASTCALL",
    "THISCALL",
    "EXTERN"
};

static
int
IsSeparator(char chr)
{
    return ((chr <= ',' && chr != '$' && chr != '#') ||
            (chr >= ':' && chr < '?') );
}

int
CompareToken(const char *token,
             const char *comparand)
{
    while(*comparand)
    {
        if(*token != *comparand) return 0;
        token++;
        comparand++;
    }

    if(IsSeparator(comparand[-1]))
    {
        return 1;
    }

    if(!IsSeparator(*token))
    {
        return 0;
    }

    return 1;
}

const char *
ScanToken(const char *token,
          char chr)
{
    while(!IsSeparator(*token))
    {
        if(*token == chr)
        {
            return token;
        }
        token++;
    }
    return 0;
}

static
const char *
ScanVersion(const char *pc,
            unsigned *pversion)
{
    char *pcEnd;

    /* Require the 0x prefix and at least one hexadecimal digit */
    if((pc[0] != '0') || (pc[1] != 'x'))
    {
        return 0;
    }

    /* Now get the version number */
    *pversion = strtoul(pc, &pcEnd, 16);
    if(pcEnd < (pc + 3))
    {
        return 0;
    }

    return pcEnd;
}

const char *
NextLine(const char *pc)
{
    while(*pc != 0)
    {
        if(pc[0] == '\n' && pc[1] == '\r') return pc + 2;
        else if(pc[0] == '\n') return pc + 1;
        pc++;
    }
    return pc;
}

int
TokenLength(const char *pc)
{
    int length = 0;

    while(!IsSeparator(*pc++))
    {
        length++;
    }

    return length;
}

const char *
NextToken(const char *pc)
{
    /* Skip token */
    while(!IsSeparator(*pc))
    {
        pc++;
    }

    /* Skip white spaces */
    while(*pc == ' ' || *pc == '\t')
    {
        pc++;
    }

    /* Check for end of line */
    if(*pc == '\n' || *pc == '\r' || *pc == 0)
    {
        return 0;
    }

    /* Check for comment */
    if(*pc == '#' || *pc == ';')
    {
        return 0;
    }

    return pc;
}

void
OutputHeader_stub(FILE *file)
{
    fprintf(file, "/* This file is generated automatically by %s, do not edit! */\n\n"
            "#include <stubs.h>\n",
            pszExecName);

    if(gbTracing)
    {
        fprintf(file, "#include <wine/debug.h>\n");
        fprintf(file, "#include <inttypes.h>\n");
        fprintf(file, "WINE_DECLARE_DEBUG_CHANNEL(relay);\n");
    }

    fprintf(file, "\n");
}

int
OutputLine_stub(FILE *file,
                EXPORT *pexp)
{
    int i;
    int bRelay = 0;
    int bInPrototype = 0;

    if(pexp->nCallingConvention != CCONV_STUB &&
       (pexp->uFlags & FL_STUB) == 0)
    {
        /* Only relay trace stdcall C functions */
        if(!gbTracing || (pexp->nCallingConvention != CCONV_STDCALL) ||
           (pexp->uFlags & FL_NORELAY) ||
           (pexp->strName.buf[0] == '?'))
        {
            return 0;
        }
        bRelay = 1;
    }

    /* Declare the "real" function */
    if(bRelay)
    {
        fprintf(file, "extern ");
        bInPrototype = 1;
    }

    do
    {
        if(pexp->uFlags & FL_REGISTER)
        {
            /* FIXME: Not sure this is right */
            fprintf(file, "void ");
        }
        else if(pexp->uFlags & FL_RET64)
        {
            fprintf(file, "__int64 ");
        }
        else
        {
            fprintf(file, "int ");
        }

        if((giArch == ARCH_X86) &&
            pexp->nCallingConvention == CCONV_STDCALL)
        {
            fprintf(file, "__stdcall ");
        }

        /* Check for C++ */
        if(pexp->strName.buf[0] == '?')
        {
            fprintf(file, "stub_function%d(", pexp->nNumber);
        }
        else
        {
            if(!bRelay || bInPrototype)
            {
                fprintf(file, "%.*s(", pexp->strName.len, pexp->strName.buf);
            }
            else
            {
                fprintf(file, "$relaytrace$%.*s(", pexp->strName.len, pexp->strName.buf);
            }
        }

        for(i = 0; i < pexp->nArgCount; i++)
        {
            if(i != 0) fprintf(file, ", ");
            switch(pexp->anArgs[i])
            {
                case ARG_LONG: fprintf(file, "long"); break;
                case ARG_PTR:  fprintf(file, "void*"); break;
                case ARG_STR:  fprintf(file, "char*"); break;
                case ARG_WSTR: fprintf(file, "wchar_t*"); break;
                case ARG_DBL:  fprintf(file, "double"); break;
                case ARG_INT64 :  fprintf(file, "__int64"); break;
                /* __int128 is not supported on x86, and int128 in spec files most often represents a GUID */
                case ARG_INT128 :  fprintf(file, "GUID"); break;
                case ARG_FLOAT: fprintf(file, "float"); break;
            }
            fprintf(file, " a%d", i);
        }

        if(bInPrototype)
        {
            fprintf(file, ");\n\n");
        }
    } while(bInPrototype--);

    if(!bRelay)
    {
        fprintf(file, ")\n{\n\tDbgPrint(\"WARNING: calling stub %.*s(",
                pexp->strName.len, pexp->strName.buf);
    }
    else
    {
        fprintf(file, ")\n{\n");
        if(pexp->uFlags & FL_REGISTER)
        {
            /* No return value */
        }
        else if(pexp->uFlags & FL_RET64)
        {
            fprintf(file, "\t__int64 retval;\n");
        }
        else
        {
            fprintf(file, "\tint retval;\n");
        }
        fprintf(file, "\tif(TRACE_ON(relay))\n\t\tDPRINTF(\"%s: %.*s(",
                pszDllName, pexp->strName.len, pexp->strName.buf);
    }

    for(i = 0; i < pexp->nArgCount; i++)
    {
        if(i != 0) fprintf(file, ",");
        switch(pexp->anArgs[i])
        {
            case ARG_LONG: fprintf(file, "0x%%lx"); break;
            case ARG_PTR:  fprintf(file, "0x%%p"); break;
            case ARG_STR:  fprintf(file, "'%%s'"); break;
            case ARG_WSTR: fprintf(file, "'%%ws'"); break;
            case ARG_DBL:  fprintf(file, "%%f"); break;
            case ARG_INT64: fprintf(file, "%%\"PRIx64\""); break;
            case ARG_INT128: fprintf(file, "'%%s'"); break;
            case ARG_FLOAT: fprintf(file, "%%f"); break;
        }
    }
    fprintf(file, ")\\n\"");

    for(i = 0; i < pexp->nArgCount; i++)
    {
        fprintf(file, ", ");
        switch(pexp->anArgs[i])
        {
            case ARG_LONG: fprintf(file, "(long)a%d", i); break;
            case ARG_PTR:  fprintf(file, "(void*)a%d", i); break;
            case ARG_STR:  fprintf(file, "(char*)a%d", i); break;
            case ARG_WSTR: fprintf(file, "(wchar_t*)a%d", i); break;
            case ARG_DBL:  fprintf(file, "(double)a%d", i); break;
            case ARG_INT64: fprintf(file, "(__int64)a%d", i); break;
            case ARG_INT128: fprintf(file, "wine_dbgstr_guid(&a%d)", i); break;
            case ARG_FLOAT: fprintf(file, "(float)a%d", i); break;
        }
    }
    fprintf(file, ");\n");

    if(pexp->nCallingConvention == CCONV_STUB)
    {
        fprintf(file, "\t__wine_spec_unimplemented_stub(\"%s\", __FUNCTION__);\n", pszDllName);
    }
    else if(bRelay)
    {
        if(pexp->uFlags & FL_REGISTER)
        {
            fprintf(file,"\t");
        }
        else
        {
            fprintf(file, "\tretval = ");
        }
        fprintf(file, "%.*s(", pexp->strName.len, pexp->strName.buf);

        for(i = 0; i < pexp->nArgCount; i++)
        {
            if(i != 0) fprintf(file, ", ");
            fprintf(file, "a%d", i);
        }
        fprintf(file, ");\n");
    }

    if(!bRelay)
    {
        fprintf(file, "\treturn 0;\n}\n\n");
    }
    else if((pexp->uFlags & FL_REGISTER) == 0)
    {
        if(pexp->uFlags & FL_RET64)
        {
            fprintf(file, "\tif(TRACE_ON(relay))\n\t\tDPRINTF(\"%s: %.*s: retval = %%\"PRIx64\"\\n\", retval);\n",
                    pszDllName, pexp->strName.len, pexp->strName.buf);
        }
        else
        {
            fprintf(file, "\tif(TRACE_ON(relay))\n\t\tDPRINTF(\"%s: %.*s: retval = 0x%%lx\\n\", retval);\n",
                    pszDllName, pexp->strName.len, pexp->strName.buf);
        }
        fprintf(file, "\treturn retval;\n}\n\n");
    }

    return 1;
}

void
Output_stublabel(FILE *fileDest,
                 char* pszSymbolName)
{
    if((giArch == ARCH_ARM) || (giArch == ARCH_ARM64))
    {
        fprintf(fileDest,
                "\tEXPORT |%s| [FUNC]\n|%s|\n",
                pszSymbolName,
                pszSymbolName);
    }
    else
    {
        fprintf(fileDest,
                "PUBLIC %s\n%s: nop\n",
                pszSymbolName,
                pszSymbolName);
    }
}

void
OutputHeader_def(FILE *file,
                 char *libname)
{
    fprintf(file,
            "; This file is generated automatically by %s, do not edit!\n\n"
            "NAME %s\n\n"
            "EXPORTS\n",
            pszExecName,
            libname);
}

int
GetStackBytes(EXPORT *pexp)
{
    const char *pc, *pcAt = NULL;

    /* Find the last at sign of the name, ignoring C++ mangled names */
    if((pexp->strName.len > 0) && (pexp->strName.buf[0] != '?'))
    {
        for(pc = pexp->strName.buf; pc < (pexp->strName.buf + pexp->strName.len); pc++)
        {
            if(*pc == '@')
            {
                pcAt = pc;
            }
        }
    }

    /* A decorated name carries the size of the argument list */
    if(pcAt && (pcAt > pexp->strName.buf))
    {
        for(pc = pcAt + 1; pc < (pexp->strName.buf + pexp->strName.len); pc++)
        {
            if((*pc < '0') || (*pc > '9'))
            {
                break;
            }
        }

        if(pc > (pcAt + 1))
        {
            return atoi(pcAt + 1);
        }
    }

    return pexp->nStackBytes;
}

void
PrintName(FILE *fileDest,
          EXPORT *pexp,
          PSTRING pstr,
          int fDeco)
{
    const char *pcName = pstr->buf;
    int nNameLength = pstr->len;
    const char* pcAt;
    char namebuffer[19];

    if((nNameLength == 1) && (pcName[0] == '@'))
    {
        sprintf(namebuffer, "ordinal%d", pexp->nOrdinal);
        pcName = namebuffer;
        nNameLength = strlen(namebuffer);
    }

    /* Check for non-x86 first */
    if(giArch != ARCH_X86)
    {
        /* Does the string already have stdcall decoration? */
        pcAt = ScanToken(pcName, '@');
        if(pcAt && (pcAt < (pcName + nNameLength)) && (pcName[0] == '_'))
        {
            /* Skip leading underscore and remove trailing decoration */
            pcName++;
            nNameLength = (int)(pcAt - pcName);
        }

        /* Print the undecorated function name */
        fprintf(fileDest, "%.*s", nNameLength, pcName);
    }
    else if(fDeco &&
            ((pexp->nCallingConvention == CCONV_STDCALL) ||
             (pexp->nCallingConvention == CCONV_FASTCALL)))
    {
        /* Does the string already have decoration? */
        pcAt = ScanToken(pcName, '@');
        if(pcAt && (pcAt < (pcName + nNameLength)))
        {
            /* Print the already decorated function name */
            fprintf(fileDest, "%.*s", nNameLength, pcName);
        }
        else
        {
            /* Print the name with the prefix and the decoration of the calling convention */
            fprintf(fileDest, "%c%.*s@%d",
                    (pexp->nCallingConvention == CCONV_FASTCALL) ? '@' : '_',
                    nNameLength, pcName, GetStackBytes(pexp));
        }
    }
    else
    {
        /* Print the undecorated function name */
        fprintf(fileDest, "%.*s", nNameLength, pcName);
    }
}

int
OutputLine_def(FILE *fileDest,
               EXPORT *pexp)
{
    DbgPrint("OutputLine_def: '%.*s'...\n", pexp->strName.len, pexp->strName.buf);
    fprintf(fileDest, " ");

    PrintName(fileDest, pexp, &pexp->strName, 0);

    if(gbImportLib)
    {
        /* Redirect to a stub function, to get the right decoration in the lib */
        fprintf(fileDest, "=_stub_");
        PrintName(fileDest, pexp, &pexp->strName, 0);
    }
    else if(pexp->strTarget.buf)
    {
        if(pexp->strName.buf[0] == '?')
        {
            //fprintf(stderr, "warning: ignoring C++ redirection %.*s -> %.*s\n",
            //        pexp->strName.len, pexp->strName.buf, pexp->strTarget.len, pexp->strTarget.buf);
        }
        else
        {
            fprintf(fileDest, "=");

            /* If the original name was decorated, decorate the target as well, forwarders excepted */
            if((giArch == ARCH_X86) && ScanToken(pexp->strName.buf, '@') &&
                !ScanToken(pexp->strTarget.buf, '@') && !ScanToken(pexp->strTarget.buf, '.') &&
                ((pexp->nCallingConvention == CCONV_STDCALL) ||
                (pexp->nCallingConvention == CCONV_FASTCALL)) )
            {
                PrintName(fileDest, pexp, &pexp->strTarget, 1);
            }
            else
            {
                /* Write the undecorated redirection name */
                fprintf(fileDest, "%.*s", pexp->strTarget.len, pexp->strTarget.buf);
            }
        }
    }
    else if(((pexp->uFlags & FL_STUB) || (pexp->nCallingConvention == CCONV_STUB)) &&
             (pexp->strName.buf[0] == '?'))
    {
        /* C++ stubs are forwarded to C stubs */
        fprintf(fileDest, "=stub_function%d", pexp->nNumber);
    }
    else if(gbTracing && ((pexp->uFlags & FL_NORELAY) == 0) && (pexp->nCallingConvention == CCONV_STDCALL) &&
            (pexp->strName.buf[0] != '?'))
    {
        /* Redirect it to the relay-tracing trampoline */
        fprintf(fileDest, "=$relaytrace$%.*s", pexp->strName.len, pexp->strName.buf);
    }

    if(pexp->uFlags & FL_NONAME)
    {
        fprintf(fileDest, " NONAME");
    }

    /* Either PRIVATE or DATA */
    if(pexp->uFlags & FL_PRIVATE)
    {
        fprintf(fileDest, " PRIVATE");
    }
    else if(pexp->nCallingConvention == CCONV_EXTERN)
    {
        fprintf(fileDest, " DATA");
    }

    fprintf(fileDest, "\n");

    return 1;
}

#define MAX_NAME_LENGTH 8192

EXPORT *gpSortExports;

int
CompareStrings(const STRING *pstr1,
               const STRING *pstr2)
{
    unsigned int i, len;

    /* Compare byte by byte, in the order the linker sorts export names */
    len = (pstr1->len < pstr2->len) ? pstr1->len : pstr2->len;
    for(i = 0; i < len; i++)
    {
        if(pstr1->buf[i] != pstr2->buf[i])
        {
            return (unsigned char)pstr1->buf[i] - (unsigned char)pstr2->buf[i];
        }
    }

    return pstr1->len - pstr2->len;
}

void
GetExportName(EXPORT *pexp,
              PSTRING pstrName)
{
    static char szBuffers[4][19];
    static unsigned int nBuffer;
    const char *pcAt;
    char *szBuffer;

    /* Start with the name from the spec file */
    *pstrName = pexp->strName;

    /* An ordinal only export is named after its ordinal, like in a def file */
    if((pstrName->len == 1) && (pstrName->buf[0] == '@'))
    {
        /* Rotate the buffers, as callers may hold more than one name */
        szBuffer = szBuffers[nBuffer++ % 4];
        pstrName->len = snprintf(szBuffer, sizeof(szBuffers[0]), "ordinal%d", pexp->nOrdinal);
        pstrName->buf = szBuffer;
        return;
    }

    /* Skip leading underscore and remove trailing decoration on other architectures */
    pcAt = ScanToken(pstrName->buf, '@');
    if((giArch != ARCH_X86) && pcAt &&
       (pcAt < (pstrName->buf + pstrName->len)) && (pstrName->buf[0] == '_'))
    {
        pstrName->buf++;
        pstrName->len = (int)(pcAt - pstrName->buf);
    }
}

int
CompareExportNames(unsigned nExport1,
                   unsigned nExport2)
{
    STRING strName1, strName2;
    int result;

    /* Compare the names first */
    GetExportName(&gpSortExports[nExport1], &strName1);
    GetExportName(&gpSortExports[nExport2], &strName2);
    result = CompareStrings(&strName1, &strName2);

    /* Equal names keep the order of the spec file */
    if(result == 0)
    {
        result = (nExport1 > nExport2) - (nExport1 < nExport2);
    }

    return result;
}

int
CompareExports(const void *pv1,
               const void *pv2)
{
    return CompareExportNames(*(const unsigned *)pv1, *(const unsigned *)pv2);
}

void
CheckNameLength(EXPORT *pexp,
                int len)
{
    /* Bail out if a formatted name does not fit into its buffer */
    if((len < 0) || (len >= MAX_NAME_LENGTH))
    {
        fprintf(stderr, "ERROR: %s line %d: name too long\n",
                pszSourceFileName, pexp->nNumber);
        exit(-1);
    }
}

void
GetTargetName(EXPORT *pexp,
              PSTRING pstrTarget)
{
    static char szBuffer[MAX_NAME_LENGTH];
    int len;

    /* Default to the export name itself */
    GetExportName(pexp, pstrTarget);

    if(gbImportLib)
    {
        /* Redirect to a stub function, like for an import library */
        len = snprintf(szBuffer, sizeof(szBuffer), "_stub_%.*s",
                       pstrTarget->len, pstrTarget->buf);
    }
    else if(pexp->strTarget.buf && (pexp->strName.buf[0] != '?'))
    {
        /* Redirect to the given target */
        *pstrTarget = pexp->strTarget;
        return;
    }
    else if(((pexp->uFlags & FL_STUB) || (pexp->nCallingConvention == CCONV_STUB)) &&
            (pexp->strName.buf[0] == '?'))
    {
        /* C++ stubs are forwarded to C stubs */
        len = snprintf(szBuffer, sizeof(szBuffer), "stub_function%d", pexp->nNumber);
    }
    else if(gbTracing && ((pexp->uFlags & FL_NORELAY) == 0) &&
            (pexp->nCallingConvention == CCONV_STDCALL) &&
            (pexp->strName.buf[0] != '?'))
    {
        /* Redirect it to the relay-tracing trampoline */
        len = snprintf(szBuffer, sizeof(szBuffer), "$relaytrace$%.*s",
                       pexp->strName.len, pexp->strName.buf);
    }
    else
    {
        return;
    }

    CheckNameLength(pexp, len);
    pstrTarget->buf = szBuffer;
    pstrTarget->len = len;
}

void
GetSymbolName(EXPORT *pexp,
              PSTRING pstrSymbol)
{
    static char szBuffer[MAX_NAME_LENGTH];
    const char *pcAt;
    int len, nStackBytes;

    /* Start with the target of the export */
    GetTargetName(pexp, pstrSymbol);

    /* Only i686 decorates symbol names */
    if(giArch != ARCH_X86)
    {
        return;
    }

    /* Mangled and already decorated names are used as is */
    pcAt = ScanToken(pstrSymbol->buf, '@');
    if(((pstrSymbol->len > 0) && (pstrSymbol->buf[0] == '?')) ||
       (pcAt && (pcAt < (pstrSymbol->buf + pstrSymbol->len))))
    {
        return;
    }

    /* Add the decoration of the calling convention */
    nStackBytes = GetStackBytes(pexp);
    switch(pexp->nCallingConvention)
    {
        case CCONV_STDCALL:
            len = snprintf(szBuffer, sizeof(szBuffer), "_%.*s@%d",
                           pstrSymbol->len, pstrSymbol->buf, nStackBytes);
            break;

        case CCONV_FASTCALL:
            len = snprintf(szBuffer, sizeof(szBuffer), "@%.*s@%d",
                           pstrSymbol->len, pstrSymbol->buf, nStackBytes);
            break;

        default:
            len = snprintf(szBuffer, sizeof(szBuffer), "_%.*s",
                           pstrSymbol->len, pstrSymbol->buf);
            break;
    }

    CheckNameLength(pexp, len);
    pstrSymbol->buf = szBuffer;
    pstrSymbol->len = len;
}

int
IsForwarder(EXPORT *pexp)
{
    /* Like in a def file, a redirection to another module contains a dot */
    return (pexp->strTarget.buf != NULL) && (pexp->strName.buf[0] != '?') &&
           (ScanToken(pexp->strTarget.buf, '.') != NULL);
}

void
OutputQuoted(FILE *fileDest,
             PSTRING pstr)
{
    unsigned int i;
    char chr;

    /* Print the string in quotes, escaping quotes and backslashes */
    fprintf(fileDest, "\"");
    for(i = 0; (int)i < pstr->len; i++)
    {
        chr = pstr->buf[i];
        if((chr == '"') || (chr == '\\'))
        {
            fprintf(fileDest, "\\");
        }
        fprintf(fileDest, "%c", chr);
    }
    fprintf(fileDest, "\"");
}

int
BuildModules(EXPORT *pexports,
             unsigned cExports,
             PVMODULE *ppmodules,
             unsigned *pcModules)
{
    PVMODULE pmodules = NULL, pmod;
    unsigned cModules = 0, cMaxModules = 0, cUnique;
    unsigned i, j;
    unsigned *anExports;
    const char *pc, *pcEnd, *pcName;
    STRING strName, strLastName;

    *ppmodules = NULL;
    *pcModules = 0;

    /* Add every export to the modules it belongs to */
    for(i = 0; i < cExports; i++)
    {
        /* Skip exports without a module and exports excluded by the version */
        if((pexports[i].strVimg.len == 0) || !pexports[i].bVersionIncluded)
        {
            continue;
        }

        pc = pexports[i].strVimg.buf;
        pcEnd = pc + pexports[i].strVimg.len;

        /* Loop all modules in the list */
        while(pc < pcEnd)
        {
            /* Get the next module name */
            pcName = pc;
            while((pc < pcEnd) && (*pc != ','))
            {
                pc++;
            }

            strName.buf = pcName;
            strName.len = (int)(pc - pcName);

            /* Find the module */
            for(j = 0; j < cModules; j++)
            {
                if(CompareStrings(&pmodules[j].strName, &strName) == 0)
                {
                    break;
                }
            }

            /* Add the module if it is not known yet */
            if(j == cModules)
            {
                if(cModules == cMaxModules)
                {
                    cMaxModules = (cMaxModules == 0) ? 16 : 2 * cMaxModules;
                    pmodules = realloc(pmodules, cMaxModules * sizeof(VMODULE));
                    if(pmodules == NULL)
                    {
                        fprintf(stderr, "ERROR: failed to allocate module array\n");
                        return -1;
                    }
                }

                pmod = &pmodules[cModules++];
                pmod->strName = strName;
                pmod->anExports = NULL;
                pmod->cMaxExports = 0;
                pmod->cExports = 0;
            }

            /* Add the export to the module */
            pmod = &pmodules[j];
            if(pmod->cExports == pmod->cMaxExports)
            {
                pmod->cMaxExports = (pmod->cMaxExports == 0) ? 64 : 2 * pmod->cMaxExports;
                anExports = realloc(pmod->anExports, pmod->cMaxExports * sizeof(unsigned));
                if(anExports == NULL)
                {
                    fprintf(stderr, "ERROR: failed to allocate export array\n");
                    return -1;
                }
                pmod->anExports = anExports;
            }
            pmod->anExports[pmod->cExports++] = i;

            /* Skip the comma */
            pc++;
        }
    }

    /* Sort the exports of each module by name */
    gpSortExports = pexports;
    for(j = 0; j < cModules; j++)
    {
        pmod = &pmodules[j];
        qsort(pmod->anExports, pmod->cExports, sizeof(unsigned), CompareExports);

        /* Keep the first export of each name only, like the linker does */
        cUnique = 0;
        for(i = 0; i < pmod->cExports; i++)
        {
            GetExportName(&pexports[pmod->anExports[i]], &strName);
            if((cUnique == 0) || (CompareStrings(&strLastName, &strName) != 0))
            {
                pmod->anExports[cUnique++] = pmod->anExports[i];
                strLastName = strName;
            }
        }

        pmod->cExports = cUnique;
    }

    *ppmodules = pmodules;
    *pcModules = cModules;
    return 0;
}

void
OutputModule_vimage(FILE *fileDest,
                    PVMODULE pmod,
                    EXPORT *pexports,
                    unsigned nModule)
{
    EXPORT *pexp;
    STRING strName, strSymbol;
    unsigned i;

    /* IMAGE_EXPORT_DIRECTORY */
    fprintf(fileDest, "    /* Module: %.*s */\n", pmod->strName.len, pmod->strName.buf);
    fprintf(fileDest, "    .balign 4\n");
    fprintf(fileDest, "__vimg_m%u_dir:\n", nModule);
    fprintf(fileDest, "    .long 0\n");
    fprintf(fileDest, "    .long 0\n");
    fprintf(fileDest, "    .short 0, 0\n");
    fprintf(fileDest, "    .rva __vimg_m%u_name\n", nModule);
    fprintf(fileDest, "    .long 1\n");
    fprintf(fileDest, "    .long %u\n", pmod->cExports);
    fprintf(fileDest, "    .long %u\n", pmod->cExports);
    fprintf(fileDest, "    .rva __vimg_m%u_eat\n", nModule);
    fprintf(fileDest, "    .rva __vimg_m%u_npt\n", nModule);
    fprintf(fileDest, "    .rva __vimg_m%u_ord\n", nModule);

    /* AddressOfFunctions */
    fprintf(fileDest, "__vimg_m%u_eat:\n", nModule);
    for(i = 0; i < pmod->cExports; i++)
    {
        pexp = &pexports[pmod->anExports[i]];
        GetExportName(pexp, &strName);

        if(IsForwarder(pexp))
        {
            /* Reference the forwarder string inside this directory */
            fprintf(fileDest, "    .rva __vimg_m%u_fwd%u /* %.*s */\n",
                    nModule, i, strName.len, strName.buf);
        }
        else
        {
            /* Reference the implementation of the export in this image */
            GetSymbolName(pexp, &strSymbol);
            fprintf(fileDest, "    .rva ");
            OutputQuoted(fileDest, &strSymbol);
            if(CompareStrings(&strSymbol, &strName) != 0)
            {
                fprintf(fileDest, " /* %.*s */", strName.len, strName.buf);
            }
            fprintf(fileDest, "\n");
        }
    }

    /* AddressOfNames */
    fprintf(fileDest, "__vimg_m%u_npt:\n", nModule);
    for(i = 0; i < pmod->cExports; i++)
    {
        fprintf(fileDest, "    .rva __vimg_m%u_str%u\n", nModule, i);
    }

    /* AddressOfNameOrdinals */
    fprintf(fileDest, "__vimg_m%u_ord:\n", nModule);
    for(i = 0; i < pmod->cExports; i++)
    {
        if((i % 8) == 0)
        {
            fprintf(fileDest, "    .short %u", i);
        }
        else
        {
            fprintf(fileDest, ", %u", i);
        }

        if(((i % 8) == 7) || (i == pmod->cExports - 1))
        {
            fprintf(fileDest, "\n");
        }
    }

    /* Export names */
    for(i = 0; i < pmod->cExports; i++)
    {
        pexp = &pexports[pmod->anExports[i]];
        GetExportName(pexp, &strName);
        fprintf(fileDest, "__vimg_m%u_str%u:\n", nModule, i);
        fprintf(fileDest, "    .asciz ");
        OutputQuoted(fileDest, &strName);
        fprintf(fileDest, "\n");
    }

    /* Forwarder strings */
    for(i = 0; i < pmod->cExports; i++)
    {
        pexp = &pexports[pmod->anExports[i]];
        if(IsForwarder(pexp))
        {
            fprintf(fileDest, "__vimg_m%u_fwd%u:\n", nModule, i);
            fprintf(fileDest, "    .asciz ");
            OutputQuoted(fileDest, &pexp->strTarget);
            fprintf(fileDest, "\n");
        }
    }

    /* Name of the module, shared with the module table entry */
    fprintf(fileDest, "__vimg_m%u_name:\n", nModule);
    fprintf(fileDest, "    .asciz ");
    OutputQuoted(fileDest, &pmod->strName);
    fprintf(fileDest, "\n__vimg_m%u_end:\n", nModule);
}

int
Output_vimage(FILE *fileDest,
              EXPORT *pexports,
              unsigned cExports)
{
    PVMODULE pmodules, pmod;
    unsigned cModules, i;

    fprintf(fileDest, "/* This file is generated automatically by %s, do not edit! */\n\n",
            pszExecName);

    /* Collect the modules and their exports */
    if(BuildModules(pexports, cExports, &pmodules, &cModules) == -1)
    {
        return -1;
    }

    if(cModules > 0)
    {
        fprintf(fileDest, "    .section .vimage,\"dr\"\n\n");

        /* MODULE_TABLE_HEADER */
        fprintf(fileDest, "    /* MODULE_TABLE_HEADER */\n__vimg_header:\n");
        fprintf(fileDest, "    .long 0x474D4956\n");
        fprintf(fileDest, "    .short 1\n");
        fprintf(fileDest, "    .short __vimg_header_end - __vimg_header\n");
        fprintf(fileDest, "    .long 12\n");
        fprintf(fileDest, "    .long %u\n", cModules);
        fprintf(fileDest, "__vimg_header_end:\n\n");

        /* MODULE_TABLE_ENTRY */
        for(i = 0; i < cModules; i++)
        {
            pmod = &pmodules[i];
            fprintf(fileDest, "    /* Module: %.*s */\n", pmod->strName.len, pmod->strName.buf);
            fprintf(fileDest, "    .rva __vimg_m%u_name\n", i);
            fprintf(fileDest, "    .rva __vimg_m%u_dir\n", i);
            fprintf(fileDest, "    .long __vimg_m%u_end - __vimg_m%u_dir\n\n", i, i);
        }

        /* Export directories */
        for(i = 0; i < cModules; i++)
        {
            OutputModule_vimage(fileDest, &pmodules[i], pexports, i);
        }
    }

    for(i = 0; i < cModules; i++)
    {
        free(pmodules[i].anExports);
    }
    free(pmodules);

    return 1;
}

void
Fatalv(const char* filename,
       unsigned nLine,
       const char *pcLine,
       const char *pc,
       size_t errorlen,
       const char *format,
       va_list argptr)
{
    unsigned i, errorpos, len;
    const char* pcLineEnd;

    /* Get the length of the line, which may be the last one without a line break */
    pcLineEnd = strpbrk(pcLine, "\r\n");
    len = pcLineEnd ? (unsigned)(pcLineEnd - pcLine) : (unsigned)strlen(pcLine);

    if(pc == NULL)
    {
        pc = pcLine + len - (len > 0);
        errorlen = 1;
    }

    errorpos = (unsigned)(pc - pcLine);

    /* Output the error message */
    fprintf(stderr, "ERROR: (%s:%u:%u): ", filename, nLine, errorpos);
    vfprintf(stderr, format, argptr);
    fprintf(stderr, "\n");

    /* Output the line with the error */
    fprintf(stderr, "> %.*s\n", len, pcLine);

    if(errorlen == 0)
    {
        errorlen = TokenLength(pc);
    }

    for(i = 0; i < errorpos + 2; i++)
    {
        fprintf(stderr, " ");
    }
    for(i = 0; i < errorlen; i++)
    {
        fprintf(stderr, "~");
    }
    fprintf(stderr, "\n");
    exit(-1);
}

void
Fatal(const char* filename,
      unsigned nLine,
      const char *pcLine,
      const char *pc,
      size_t errorlen,
      const char *format,
      ...)
{
    va_list argptr;

    va_start(argptr, format);
    Fatalv(filename, nLine, pcLine, pc, errorlen, format, argptr);
    va_end(argptr);
}

EXPORT *
ParseFile(char* pcStart,
          unsigned *cExports)
{
    EXPORT *pexports;
    const char *pc, *pcLine;
    int cLines, nLine;
    EXPORT exp;
    int included;

    *cExports = 0;

    //fprintf(stderr, "info: line %d, pcStart:'%.30s'\n", nLine, pcStart);

    /* Count the lines */
    for(cLines = 1, pcLine = pcStart; *pcLine; pcLine = NextLine(pcLine), cLines++)
    {
        /* Nothing */
    }

    /* Allocate an array of EXPORT structures */
    pexports = malloc(cLines * sizeof(EXPORT));
    if(pexports == NULL)
    {
        fprintf(stderr, "ERROR: %s: failed to allocate EXPORT array of %u elements\n", pszSourceFileName, cLines);
        return NULL;
    }

    /* Loop all lines */
    nLine = 1;
    exp.nNumber = 0;
    for(pcLine = pcStart; *pcLine; pcLine = NextLine(pcLine), nLine++)
    {
        pc = pcLine;

        exp.strName.buf = NULL;
        exp.strName.len = 0;
        exp.strTarget.buf = NULL;
        exp.strTarget.len = 0;
        exp.strVimg.buf = NULL;
        exp.strVimg.len = 0;
        exp.nArgCount = 0;
        exp.uFlags = 0;
        exp.nNumber++;
        exp.nStartVersion = 0;
        exp.nEndVersion = 0xFFFFFFFF;
        exp.bVersionIncluded = 1;

        /* Skip white spaces */
        while(*pc == ' ' || *pc == '\t') pc++;

        /* Check for line break or comment */
        if((*pc == '\r') || (*pc == '\n') ||
            (*pc == ';') || (*pc == '#'))
        {
            continue;
        }

        /* On EOF we are done */
        if(*pc == 0)
        {
            return pexports;
        }

        /* Now we should get either an ordinal or @ */
        if(*pc == '@')
        {
            exp.nOrdinal = -1;
        }
        else if((*pc >= '0') && (*pc <= '9'))
        {
            char* end;
            long int number = strtol(pc, &end, 10);
            if((*end != ' ') && (*end != '\t'))
            {
                Fatal(pszSourceFileName, nLine, pcLine, end, 0, "Unexpected character(s) after ordinal");
            }

            if((number < 0) || (number > 0xFFFE))
            {
                Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Invalid value for ordinal");
            }

            exp.nOrdinal = number;

            /* The import lib should contain the ordinal only if -ordinal was specified */
            if(!gbImportLib)
            {
                exp.uFlags |= FL_ORDINAL;
            }
        }
        else
        {
            Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Expected '@' or ordinal");
        }

        /* Go to next token (type) */
        if(!(pc = NextToken(pc)))
        {
            Fatal(pszSourceFileName, nLine, pcLine, pc, 1, "Unexpected end of line");
        }

        //fprintf(stderr, "info: Token:'%.*s'\n", TokenLength(pc), pc);

        /* Now we should get the type */
        if(CompareToken(pc, "stdcall"))
        {
            exp.nCallingConvention = CCONV_STDCALL;
        }
        else if(CompareToken(pc, "cdecl") ||
                 CompareToken(pc, "varargs"))
        {
            exp.nCallingConvention = CCONV_CDECL;
        }
        else if(CompareToken(pc, "fastcall"))
        {
            exp.nCallingConvention = CCONV_FASTCALL;
        }
        else if(CompareToken(pc, "thiscall"))
        {
            exp.nCallingConvention = CCONV_THISCALL;
        }
        else if(CompareToken(pc, "extern"))
        {
            exp.nCallingConvention = CCONV_EXTERN;
        }
        else if(CompareToken(pc, "stub"))
        {
            exp.nCallingConvention = CCONV_STUB;
        }
        else
        {
            Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Invalid calling convention");
        }

        /* Go to next token (options or name) */
        if(!(pc = NextToken(pc)))
        {
            Fatal(pszSourceFileName, nLine, pcLine, pc, 1, "Unexpected end of line");
        }

        /* Handle options */
        included = 1;
        while(*pc == '-')
        {
            if(CompareToken(pc, "-arch="))
            {
                /* Default to not included */
                included = 0;
                pc += 5;

                /* Look if we are included */
                do
                {
                    pc++;
                    if(CompareToken(pc, pszArchString) ||
                        CompareToken(pc, pszArchString2))
                    {
                        included = 1;
                    }

                    /* Skip to next arch or end */
                    while(*pc > ',')
                    {
                        pc++;
                    }
                } while(*pc == ',');
            }
            else if(CompareToken(pc, "-i386"))
            {
                if(giArch != ARCH_X86)
                {
                    included = 0;
                }
            }
            else if(CompareToken(pc, "-vimg="))
            {
                exp.strVimg.buf = pc + 6;
                pc += 5;

                /* Skip the module list */
                do
                {
                    pc++;
                    if(*pc <= ',')
                    {
                        Fatal(pszSourceFileName, nLine, pcLine, pc, 1, "Missing module name");
                    }

                    /* Skip to next module or end */
                    while(*pc > ',')
                    {
                        pc++;
                    }
                } while(*pc == ',');

                exp.strVimg.len = (int)(pc - exp.strVimg.buf);
            }
            else if(CompareToken(pc, "-version="))
            {
                const char *pcVersionStart = pc + 9;
                const char *pcNext;

                /* Default to not included */
                exp.bVersionIncluded = 0;
                pc += 8;

                /* Look if we are included */
                do
                {
                    unsigned version, endversion;
                    int nLength;

                    /* Get the version number */
                    pc++;
                    nLength = TokenLength(pc);
                    pcNext = ScanVersion(pc, &version);
                    if(!pcNext)
                    {
                        Fatal(pszSourceFileName, nLine, pcLine, pc, (nLength > 0) ? nLength : 1,
                              "Expected hexadecimal version number");
                    }
                    pc = pcNext;
                    endversion = version;

                    /* Check if it's a range */
                    if(pc[0] == '+')
                    {
                        endversion = 0xFFF;
                        pc++;
                    }
                    else if(pc[0] == '-')
                    {
                        /* Get the version number the range ends with */
                        pc++;
                        nLength = TokenLength(pc);
                        pcNext = ScanVersion(pc, &endversion);
                        if(!pcNext)
                        {
                            Fatal(pszSourceFileName, nLine, pcLine, pc, (nLength > 0) ? nLength : 1,
                                  "Expected hexadecimal version number");
                        }
                        pc = pcNext;
                    }

                    /* Check for degenerate range */
                    if(version > endversion)
                    {
                        Fatal(pszSourceFileName,
                              nLine,
                              pcLine,
                              pcVersionStart,
                              pc - pcVersionStart,
                              "Invalid version range");
                    }

                    /* Only another range or the end of the option may follow */
                    if((*pc != ',') && !IsSeparator(*pc))
                    {
                        Fatal(pszSourceFileName, nLine, pcLine, pc, TokenLength(pc),
                              "Unexpected character(s) after version");
                    }

                    exp.nStartVersion = version;
                    exp.nEndVersion = endversion;

                    /* Now compare the range with our version */
                    if((guOsVersion >= version) &&
                        (guOsVersion <= endversion))
                    {
                        exp.bVersionIncluded = 1;
                    }
                } while(*pc == ',');
            }
            else if(CompareToken(pc, "-private"))
            {
                exp.uFlags |= FL_PRIVATE;
            }
            else if(CompareToken(pc, "-noname"))
            {
                exp.uFlags |= FL_ORDINAL | FL_NONAME;
            }
            else if(CompareToken(pc, "-ordinal"))
            {
                exp.uFlags |= FL_ORDINAL;
            }
            else if(CompareToken(pc, "-stub"))
            {
                exp.uFlags |= FL_STUB;
            }
            else if(CompareToken(pc, "-norelay"))
            {
                exp.uFlags |= FL_NORELAY;
            }
            else if(CompareToken(pc, "-ret64"))
            {
                exp.uFlags |= FL_RET64;
            }
            else if(CompareToken(pc, "-register"))
            {
                exp.uFlags |= FL_REGISTER;
            }
            else
            {
                fprintf(stdout,
                        "INFO: %s line %d: Ignored option: '%.*s'\n",
                        pszSourceFileName,
                        nLine,
                        TokenLength(pc),
                        pc);
            }

            /* Go to next token */
            pc = NextToken(pc);
        }

        /* If arch didn't match ours, skip this entry */
        if(!included)
        {
            continue;
        }

        /* Get name */
        exp.strName.buf = pc;
        exp.strName.len = TokenLength(pc);

        /* Check for autoname */
        if((exp.strName.len == 1) && (exp.strName.buf[0] == '@'))
        {
            exp.uFlags |= FL_ORDINAL | FL_NONAME;
        }

        /* Handle parameters */
        exp.nStackBytes = 0;
        if(exp.nCallingConvention != CCONV_EXTERN &&
           exp.nCallingConvention != CCONV_STUB)
        {
            /* Go to next token */
            if(!(pc = NextToken(pc)))
            {
                Fatal(pszSourceFileName, nLine, pcLine, pc, 1, "Unexpected end of line");
            }

            /* Verify syntax */
            if(*pc++ != '(')
            {
                Fatal(pszSourceFileName, nLine, pcLine, pc - 1, 0, "Expected '('");
            }

            /* Skip whitespaces */
            while(*pc == ' ' || *pc == '\t') pc++;

            exp.nStackBytes = 0;
            while(*pc >= '0')
            {
                /* Bail out before the argument array is full */
                if(exp.nArgCount >= MAX_ARGUMENTS)
                {
                    Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Too many arguments");
                }

                if(CompareToken(pc, "long"))
                {
                    exp.nStackBytes += 4;
                    exp.anArgs[exp.nArgCount] = ARG_LONG;
                }
                else if(CompareToken(pc, "double"))
                {
                    exp.nStackBytes += 8;
                    exp.anArgs[exp.nArgCount] = ARG_DBL;
                }
                else if(CompareToken(pc, "ptr"))
                {
                    exp.nStackBytes += 4; // sizeof(void*) on x86
                    exp.anArgs[exp.nArgCount] = ARG_PTR;
                }
                else if(CompareToken(pc, "str"))
                {
                    exp.nStackBytes += 4; // sizeof(void*) on x86
                    exp.anArgs[exp.nArgCount] = ARG_STR;
                }
                else if(CompareToken(pc, "wstr"))
                {
                    exp.nStackBytes += 4; // sizeof(void*) on x86
                    exp.anArgs[exp.nArgCount] = ARG_WSTR;
                }
                else if(CompareToken(pc, "int64"))
                {
                    exp.nStackBytes += 8;
                    exp.anArgs[exp.nArgCount] = ARG_INT64;
                }
                else if(CompareToken(pc, "int128"))
                {
                    exp.nStackBytes += 16;
                    exp.anArgs[exp.nArgCount] = ARG_INT128;
                }
                else if(CompareToken(pc, "float"))
                {
                    exp.nStackBytes += 4;
                    exp.anArgs[exp.nArgCount] = ARG_FLOAT;
                }
                else
                {
                    Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Unrecognized type");
                }

                exp.nArgCount++;

                /* Go to next parameter */
                if(!(pc = NextToken(pc)))
                {
                    Fatal(pszSourceFileName, nLine, pcLine, pc, 1, "Unexpected end of line");
                }
            }

            /* Check syntax */
            if(*pc++ != ')')
            {
                Fatal(pszSourceFileName, nLine, pcLine, pc - 1, 0, "Expected ')'");
            }
        }

        /* Handle special stub cases */
        if(exp.nCallingConvention == CCONV_STUB)
        {
            /* Check for c++ mangled name */
            if(pc[0] == '?')
            {
                //printf("Found c++ mangled name...\n");
                //
            }
            else
            {
                /* Check for stdcall name */
                const char *p = ScanToken(pc, '@');
                if(p && (p - pc < exp.strName.len))
                {
                    int i;

                    /* Truncate the name to before the @ */
                    exp.strName.len = (int)(p - pc);
                    if(exp.strName.len < 1)
                    {
                        Fatal(pszSourceFileName, nLine, pcLine, p, 1, "Unexpected @");
                    }
                    exp.nStackBytes = atoi(p + 1);
                    exp.nArgCount =  exp.nStackBytes / 4;
                    exp.nCallingConvention = CCONV_STDCALL;
                    exp.uFlags |= FL_STUB;
                    if(exp.nArgCount > MAX_ARGUMENTS)
                    {
                        Fatal(pszSourceFileName, nLine, pcLine, p, 0, "Too many arguments");
                    }

                    for(i = 0; i < exp.nArgCount; i++)
                    {
                        exp.anArgs[i] = ARG_LONG;
                    }
                }
            }
        }

        /* Get optional redirection */
        pc = NextToken(pc);
        if(pc)
        {
            exp.strTarget.buf = pc;
            exp.strTarget.len = TokenLength(pc);

            /* Check syntax (end of line) */
            if(NextToken(pc))
            {
                Fatal(pszSourceFileName, nLine, pcLine, NextToken(pc), 0, "Excess token(s) at end of definition");
            }

            /* Don't relay-trace forwarded functions */
            exp.uFlags |= FL_NORELAY;
        }
        else
        {
            exp.strTarget.buf = NULL;
            exp.strTarget.len = 0;
        }

        /* Check for no-name without ordinal */
        if((exp.uFlags & FL_ORDINAL) && (exp.nOrdinal == -1))
        {
            Fatal(pszSourceFileName, nLine, pcLine, pc, 0, "Ordinal export without ordinal");
        }

        pexports[*cExports] = exp;
        (*cExports)++;
        gbDebug = 0;
    }

    return pexports;
}

int
ApplyOrdinals(EXPORT* pexports,
              unsigned cExports)
{
    unsigned short i, j;
    char* used;

    /* Allocate a table to mark used ordinals */
    used = malloc(65536);
    if(used == NULL)
    {
        fprintf(stderr, "Failed to allocate memory for ordinal use table\n");
        return -1;
    }
    memset(used, 0, 65536);

    /* Pass 1: mark the ordinals that are already used */
    for(i = 0; i < cExports; i++)
    {
        if(pexports[i].uFlags & FL_ORDINAL)
        {
            if(used[pexports[i].nOrdinal] != 0)
            {
                fprintf(stderr, "Found duplicate ordinal: %u\n", pexports[i].nOrdinal);
                return -1;
            }
            used[pexports[i].nOrdinal] = 1;
        }
    }

    /* Pass 2: apply available ordinals */
    for(i = 0, j = 1; i < cExports; i++)
    {
        if((pexports[i].uFlags & FL_ORDINAL) == 0 && pexports[i].bVersionIncluded)
        {
            while(used[j] != 0)
            {
                j++;
            }

            pexports[i].nOrdinal = j;
            used[j] = 1;
        }
    }

    free(used);
    return 0;
}

void usage(void)
{
    printf("XTchain SPEC Compiler Version %s\n"
           "Syntax: %s [<options> ...] <spec file>\n\n"
           "Possible options:\n"
           "  -h --help               print this help screen\n"
           "  -d=<file>               generate a def file\n"
           "  -s=<file>               generate a stub file\n"
           "  -v=<file>               generate a virtual module table (.S file)\n"
           "  -n=<name>               name of the dll\n"
           "  -a=<arch>               set architecture to one of: aarch64, armv7, i686, x86_64\n"
           "  --implib                generate a def file for an import library\n"
           "  --no-private-warnings   suppress warnings about symbols that should be private\n"
           "  --with-tracing          generate wine-like \"+relay\" trace trampolines (needs -s)\n",
           XTCSPECC_VERSION,
           pszExecName);
}

int main(int argc,
         char *argv[])
{
    size_t nFileSize;
    char *pszSource, *pszDefFileName = NULL, *pszStubFileName = NULL;
    char *pszVimageFileName = NULL;
    const char* pszVersionOption = "--version=";
    const char* pcVersion;
    char achDllName[40];
    FILE *file;
    int nResult;
    unsigned cExports = 0, i;
    EXPORT *pexports;

    /* Read architecture from executable name */
    split_argv(argv[0], NULL, NULL, &pszArchString, &pszExecName);
    if(pszArchString)
    {
        pszArchString = strtok(pszArchString, "-");
    }

    if(argc < 2)
    {
        usage();
        return -1;
    }

    /* Read options */
    for(i = 1; i < (unsigned)argc && *argv[i] == '-'; i++)
    {
        if((strcasecmp(argv[i], "--help") == 0) ||
            (strcasecmp(argv[i], "-h") == 0))
        {
            usage();
            return 0;
        }
        else if(argv[i][1] == 'd' && argv[i][2] == '=')
        {
            pszDefFileName = argv[i] + 3;
        }
        else if(argv[i][1] == 's' && argv[i][2] == '=')
        {
            pszStubFileName = argv[i] + 3;
        }
        else if(argv[i][1] == 'v' && argv[i][2] == '=')
        {
            pszVimageFileName = argv[i] + 3;
        }
        else if(argv[i][1] == 'n' && argv[i][2] == '=')
        {
            pszDllName = argv[i] + 3;
        }
        else if(argv[i][1] == 'a' && argv[i][2] == '=')
        {
            pszArchString = argv[i] + 3;
        }
        else if(strncasecmp(argv[i], pszVersionOption, strlen(pszVersionOption)) == 0)
        {
            /* The version must be a hexadecimal number */
            pcVersion = ScanVersion(argv[i] + strlen(pszVersionOption), &guOsVersion);
            if(!pcVersion || *pcVersion)
            {
                fprintf(stderr, "Invalid version: %s\n", argv[i]);
                return -1;
            }
        }
        else if(strcasecmp(argv[i], "--implib") == 0)
        {
            gbImportLib = 1;
        }
        else if(strcasecmp(argv[i], "--no-private-warnings") == 0)
        {
            gbNotPrivateNoWarn = 1;
        }
        else if(strcasecmp(argv[i], "--with-tracing") == 0)
        {
            gbTracing = 1;
        }
        else
        {
            fprintf(stderr, "Unrecognized option: %s\n", argv[i]);
            return -1;
        }
    }

    if(i >= (unsigned)argc)
    {
        fprintf(stderr, "Error: no spec file specified.\n");
        return -1;
    }

    /* The stub file may be given after the tracing option */
    if(gbTracing && !pszStubFileName)
    {
        fprintf(stderr, "Error: cannot use --with-tracing without -s option.\n");
        return -1;
    }

    if(pszArchString)
    {
        if((strcasecmp(pszArchString, "i386") == 0) || (strcasecmp(pszArchString, "i686") == 0))
        {
            giArch = ARCH_X86;
            gpszUnderscore = "_";
        }
        else if((strcasecmp(pszArchString, "x86_64") == 0) || (strcasecmp(pszArchString, "amd64") == 0))
        {
            giArch = ARCH_AMD64;
        }
        else if((strcasecmp(pszArchString, "arm") == 0) || (strcasecmp(pszArchString, "armv7") == 0))
        {
            giArch = ARCH_ARM;
        }
        else if((strcasecmp(pszArchString, "aarch64") == 0) || (strcasecmp(pszArchString, "arm64") == 0))
        {
            giArch = ARCH_ARM64;
        }
        else
        {
            printf("Invalid architecture specified.\n");
            exit(-1);
        }
    } 
    else
    {
        printf("No architecture specified.\n");
        exit(-1);
    }

    if((giArch == ARCH_AMD64) || (giArch == ARCH_ARM64))
    {
        pszArchString2 = "win64";
    }
    else
    {
        pszArchString2 = "win32";
    }
    /* Set a default dll name */
    if(!pszDllName)
    {
        char *p1, *p2;
        size_t len;

        p1 = strrchr(argv[i], '\\');
        if(!p1) p1 = strrchr(argv[i], '/');
        p2 = p1 = p1 ? p1 + 1 : argv[i];

        /* walk up to '.' */
        while(*p2 != '.' && *p2 != 0) p2++;
        len = p2 - p1;
        if(len >= sizeof(achDllName) - 5)
        {
            fprintf(stderr, "name too long: %s\n", p1);
            return -2;
        }

        strncpy(achDllName, p1, len);
        strncpy(achDllName + len, ".dll", sizeof(achDllName) - len);
        pszDllName = achDllName;
    }

    /* Open input file */
    pszSourceFileName = argv[i];
    file = fopen(pszSourceFileName, "r");
    if(!file)
    {
        fprintf(stderr, "error: could not open file %s\n", pszSourceFileName);
        return -3;
    }

    /* Get file size */
    fseek(file, 0, SEEK_END);
    nFileSize = ftell(file);
    rewind(file);

    /* Allocate memory buffer */
    pszSource = malloc(nFileSize + 1);
    if(!pszSource)
    {
        fclose(file);
        return -4;
    }

    /* Load input file into memory */
    nFileSize = fread(pszSource, 1, nFileSize, file);
    fclose(file);

    /* Zero terminate the source */
    pszSource[nFileSize] = '\0';

    /* Skip the UTF-8 byte order mark */
    if((nFileSize >= 3) && (memcmp(pszSource, "\xEF\xBB\xBF", 3) == 0))
    {
        pszSource += 3;
    }

    pexports = ParseFile(pszSource, &cExports);
    if(pexports == NULL)
    {
        fprintf(stderr, "error: could not parse file!\n");
        return -1;
    }

    if(pszDefFileName)
    {
        /* Open output file */
        file = fopen(pszDefFileName, "w");
        if(!file)
        {
            fprintf(stderr, "error: could not open output file %s\n", argv[i + 1]);
            return -5;
        }

        OutputHeader_def(file, pszDllName);

        for(i = 0; i < cExports; i++)
        {
            if(pexports[i].bVersionIncluded)
                 OutputLine_def(file, &pexports[i]);
        }

        fclose(file);
    }

    if(pszStubFileName)
    {
        /* Open output file */
        file = fopen(pszStubFileName, "w");
        if(!file)
        {
            fprintf(stderr, "error: could not open output file %s\n", argv[i + 1]);
            return -5;
        }

        OutputHeader_stub(file);

        for(i = 0; i < cExports; i++)
        {
            if(pexports[i].bVersionIncluded)
                OutputLine_stub(file, &pexports[i]);
        }

        fclose(file);
    }

    if(pszVimageFileName)
    {
        /* Open output file */
        file = fopen(pszVimageFileName, "w");
        if(!file)
        {
            fprintf(stderr, "error: could not open output file %s\n", pszVimageFileName);
            return -5;
        }

        nResult = Output_vimage(file, pexports, cExports);

        fclose(file);

        if(nResult == -1)
        {
            return -1;
        }
    }

    free(pexports);

    return 0;
}
