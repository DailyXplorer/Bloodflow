#include "roots_windows.c"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

static HCERTSTORE open_store(LPCWSTR name, DWORD where) {
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, where, name);
}

static int is_trusted(PCCERT_CONTEXT root) {
    HCERTSTORE store = open_store(L"ROOT", CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG);
    assert(store);
    PCCERT_CONTEXT found = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, root, NULL);
    if (found) CertFreeCertificateContext(found);
    CertCloseStore(store, 0);
    return found != NULL;
}

static void take_from(LPCWSTR name, PCCERT_CONTEXT root) {
    HCERTSTORE store = open_store(name, CERT_SYSTEM_STORE_LOCAL_MACHINE);
    if (!store) return;
    PCCERT_CONTEXT found = CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, root, NULL);
    if (found) CertDeleteCertificateFromStore(found);
    CertCloseStore(store, 0);
}

static void put_back(PCCERT_CONTEXT root) {
    HCERTSTORE store = open_store(L"AuthRoot", CERT_SYSTEM_STORE_LOCAL_MACHINE);
    assert(store && CertAddCertificateContextToStore(store, root, CERT_STORE_ADD_USE_EXISTING, NULL));
    CertCloseStore(store, 0);
}

static int windows_may_add_roots(void) {
    DWORD forbidden = 0, size = sizeof(forbidden);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Policies\\Microsoft\\SystemCertificates\\AuthRoot", L"DisableRootAutoUpdate",
                 RRF_RT_REG_DWORD, NULL, &forbidden, &size);
    return forbidden == 0;
}

static int may_change_roots(void) {
    HCERTSTORE store = open_store(L"AuthRoot", CERT_SYSTEM_STORE_LOCAL_MACHINE);
    if (store) CertCloseStore(store, 0);
    return store && windows_may_add_roots();
}

static int take_away(PCCERT_CONTEXT root) {
    take_from(L"AuthRoot", root);
    take_from(L"Root", root);
    CertResyncCertificateChainEngine(NULL);
    return !is_trusted(root);
}

static const char *place(int trusted) { return trusted ? "trusted" : "missing"; }

static int comes_back(const char *pem) {
    PCCERT_CONTEXT root = read_root(pem);
    int before = is_trusted(root), gone = take_away(root);
    bfl_roots_complete();
    int after = is_trusted(root);
    printf("root of %lu bytes: %s, then %s, then %s\n", root->cbCertEncoded, place(before), place(!gone), place(after));
    if (before && !after) put_back(root);
    CertFreeCertificateContext(root);
    return gone && after;
}

static void both_can_be_read(void) {
    for (size_t i = 0; i < ARRAYSIZE(kRoots); i++) {
        PCCERT_CONTEXT root = read_root(kRoots[i]);
        assert(root && root->cbCertEncoded > 500);
        CertFreeCertificateContext(root);
    }
}

int main(void) {
    int good = 1;
    both_can_be_read();
    if (!may_change_roots()) {
        puts("not checked that Windows adds a missing root certificate: it takes an administrator, on a PC that may add them");
        return 0;
    }
    for (size_t i = 0; i < ARRAYSIZE(kRoots); i++) good &= comes_back(kRoots[i]);
    return good ? 0 : 1;
}
