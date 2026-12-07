adad base = 2 kardo

adad jama(adad a, adad b) {
    adad result = a + b kardo
    wapis result kardo
}

adad factorial(adad n) {
    agar (n chota barabar 1) {
        wapis 1 kardo
    }
    wapis n * factorial(n - 1) kardo
}

ishariya half(ishariya value) {
    wapis value / 2 kardo
}

jumla greeting() {
    wapis "Salam" kardo
}

khali announce(jumla text) {
    dikhao(text) kardo
    wapis kardo
}

dikhao(jama(base, 3)) kardo
dikhao(factorial(5)) kardo
dikhao(half(7)) kardo
announce(greeting()) kardo
wapis 0 kardo
