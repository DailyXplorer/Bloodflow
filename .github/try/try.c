#include "roots_windows.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int trusted(PCCERT_CONTEXT root) {
    HCERTSTORE s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG, L"ROOT");
    PCCERT_CONTEXT f = CertFindCertificateInStore(s, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, root, NULL);
    CertCloseStore(s, 0);
    return f != NULL;
}

static void take(LPCWSTR name, DWORD where, PCCERT_CONTEXT root) {
    HCERTSTORE s = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, where, name);
    if (!s) { printf("  store %ls %lx: error %lu\n", name, where, GetLastError()); return; }
    PCCERT_CONTEXT f = CertFindCertificateInStore(s, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, root, NULL);
    printf("  store %ls %lx: %s\n", name, where, f ? (CertDeleteCertificateFromStore(f) ? "deleted" : "not deletable") : "not in it");
    CertCloseStore(s, 0);
}

static PCCERT_CONTEXT read_file(const char *path) {
    static char text[1 << 16];
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    fclose(f);
    return read_root(text);
}

int main(int n, char **a) {
    PCCERT_CONTEXT root = read_root(kRoots[atoi(a[2])]);
    if (!strcmp(a[1], "take")) {
        take(L"AuthRoot", CERT_SYSTEM_STORE_LOCAL_MACHINE, root);
        take(L"Root", CERT_SYSTEM_STORE_LOCAL_MACHINE, root);
        take(L"Root", CERT_SYSTEM_STORE_CURRENT_USER, root);
        printf("  trusted now: %d\n", trusted(root));
        return 0;
    }
    if (!strcmp(a[1], "is")) { printf("  trusted now: %d\n", trusted(root)); return 0; }
    PCCERT_CONTEXT what = !strcmp(a[3], "self") ? root : read_file(a[3]);
    HCERTCHAINENGINE engine = atoi(a[4]) ? HCCE_LOCAL_MACHINE : HCCE_CURRENT_USER;
    char web[] = szOID_PKIX_KP_SERVER_AUTH;
    LPSTR uses[] = { web };
    CERT_CHAIN_PARA wanted = { .cbSize = sizeof(wanted), .dwUrlRetrievalTimeout = 15000 };
    if (atoi(a[5])) wanted.RequestedUsage = (CERT_USAGE_MATCH){ USAGE_MATCH_TYPE_AND, { 1, uses } };
    PCCERT_CHAIN_CONTEXT chain = NULL;
    ULONGLONG t = GetTickCount64();
    BOOL ok = CertGetCertificateChain(engine, what, NULL, n > 6 ? what->hCertStore : NULL, &wanted, 0, NULL, &chain);
    printf("  %s engine=%s usage=%s: ok=%d error=%lx info=%lx length=%lu in %llu ms, trusted now: %d", a[3], a[4], a[5], ok,
           chain ? chain->TrustStatus.dwErrorStatus : GetLastError(), chain ? chain->TrustStatus.dwInfoStatus : 0,
           chain && chain->cChain ? chain->rgpChain[0]->cElement : 0, GetTickCount64() - t, trusted(root));
    Sleep(3000);
    printf(", after 3 s: %d\n", trusted(root));
    return 0;
}
