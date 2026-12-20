#include "demo_navigation.h"

void demo_navigation_init(demo_navigation_t *navigation) {
    if (navigation) navigation->page = NULL;
}

void demo_navigation_enter_page(demo_navigation_t *navigation, const demo_entry_t *page) {
    if (navigation) navigation->page = page;
}

void demo_navigation_dispatch(demo_navigation_t *navigation, bsp_btn_t btn, bsp_btn_ev_t ev) {
    if (!navigation || !navigation->page || !navigation->page->key) return;
    navigation->page->key(btn, ev);
}
