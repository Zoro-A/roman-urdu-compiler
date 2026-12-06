adad counter = 0 kardo

adad increment() {
    counter = counter + 1 kardo
    wapis counter kardo
}

harf marker() {
    wapis 'Z' kardo
}

jumla echo(jumla text) {
    wapis text kardo
}

muntaqi even(adad n) {
    wapis n % 2 barabar 0 kardo
}

adad first() {
    fehrist values[2] = {3, 4} kardo
    wapis values[0] + values[1] kardo
}

khali message() {
    dikhao("done") kardo
}

dikhao(increment()) kardo
dikhao(increment()) kardo
dikhao(marker()) kardo
dikhao(echo("hello")) kardo
dikhao(even(8)) kardo
dikhao(first()) kardo
message() kardo
wapis 0 kardo
