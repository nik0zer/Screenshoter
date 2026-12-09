#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <windows.h>
#include <windns.h>
#include <iphlpapi.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>

// A timed-out resolve can complete after the caller has returned.
typedef struct {
    LONG refs;
    HANDLE event;
    DNS_SERVICE_RESOLVE_REQUEST request;
    DNS_SERVICE_CANCEL cancel;
    WCHAR name[128];
    DWORD ip;
} Resolve;
static void release_resolve(Resolve *job) {
    if (InterlockedDecrement(&job->refs) == 0) {
        CloseHandle(job->event);
        free(job);
    }
}
static void WINAPI resolved(DWORD status, void *ctx, PDNS_SERVICE_INSTANCE result) {
    Resolve *job = ctx;
    if (!status && result && result->ip4Address)
        job->ip = *result->ip4Address;
    if (result)
        DnsServiceFreeInstance(result);
    SetEvent(job->event);
    release_resolve(job);
}
static void service_name(WCHAR *name, const char *key) {
    swprintf(name, 128, L"ss-%.40hs._screenshoter._tcp.local", key);
}
DWORD resolve_service(const char *key) {
    Resolve *job = calloc(1, sizeof(*job));
    if (!job)
        return 0;
    job->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!job->event) {
        free(job);
        return 0;
    }
    job->refs = 2;
    service_name(job->name, key);
    job->request.Version = 1;
    job->request.QueryName = job->name;
    job->request.pQueryContext = job;
    job->request.pResolveCompletionCallback = resolved;
    DWORD ip = 0;
    if (DnsServiceResolve(&job->request, &job->cancel) == DNS_REQUEST_PENDING) {
        if (WaitForSingleObject(job->event, 2800) == WAIT_OBJECT_0)
            ip = job->ip;
        else
            DnsServiceResolveCancel(&job->cancel);
    } else
        release_resolve(job);
    release_resolve(job);
    return ip;
}

typedef struct {
    DNS_SERVICE_REGISTER_REQUEST request;
    HANDLE done;
    DWORD status;
} Registration;
static void WINAPI registered(DWORD status, void *ctx, PDNS_SERVICE_INSTANCE result) {
    Registration *r = ctx;
    r->status = status;
    if (result)
        DnsServiceFreeInstance(result);
    SetEvent(r->done);
}
static void free_registration(Registration *r) {
    if (r->request.pServiceInstance)
        DnsServiceFreeInstance(r->request.pServiceInstance);
    if (r->done)
        CloseHandle(r->done);
    free(r);
}
void *publish_service(const char *key) {
    WCHAR name[128], host[260];
    DWORD size = 250;
    if (!GetComputerNameExW(ComputerNameDnsHostname, host, &size))
        return NULL;
    wcscat(host, L".local");
    service_name(name, key);
    Registration *r = calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    r->request.Version = 1;
    r->request.pServiceInstance =
        DnsServiceConstructInstance(name, host, NULL, NULL, 49372, 0, 0, 0, NULL, NULL);
    r->request.pRegisterCompletionCallback = registered;
    r->request.pQueryContext = r;
    if (!r->done || !r->request.pServiceInstance ||
        DnsServiceRegister(&r->request, NULL) != DNS_REQUEST_PENDING) {
        free_registration(r);
        return NULL;
    }
    WaitForSingleObject(r->done, INFINITE);
    if (r->status) {
        free_registration(r);
        return NULL;
    }
    return r;
}
void unpublish_service(void *handle) {
    Registration *r = handle;
    if (DnsServiceDeRegister(&r->request, NULL) == DNS_REQUEST_PENDING)
        WaitForSingleObject(r->done, INFINITE);
    free_registration(r);
}
int neighbor_mac(DWORD ip, char *out) {
    ULONG size = 0;
    if (GetIpNetTable(NULL, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    PMIB_IPNETTABLE t = malloc(size);
    if (!t)
        return 0;
    int found = 0;
    if (GetIpNetTable(t, &size, FALSE) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries; i++) {
            MIB_IPNETROW *r = &t->table[i];
            if (r->dwAddr != ip || r->dwPhysAddrLen != 6 || r->dwType < 3)
                continue;
            BYTE *b = r->bPhysAddr;
            snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", b[0], b[1], b[2], b[3], b[4], b[5]);
            found = 1;
            break;
        }
    free(t);
    return found;
}
