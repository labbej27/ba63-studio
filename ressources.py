#!/usr/bin/env python3
"""Fabrique police.h (points de l'aperçu) et studio.ico. Utile seulement pour les modifier."""
import io, struct, sys, unicodedata
from PIL import Image, ImageDraw

# Police 5x7 classique, codes 0x20 à 0x7E : 5 colonnes, bit 0 = point du haut.
ASCII = """
0000000000 00005F0000 0007000700 147F147F14 242A7F2A12 2313086462 3649552250 0005030000
001C224100 0041221C00 14083E0814 08083E0808 0050300000 0808080808 0060600000 2010080402
3E5149453E 00427F4000 4261514946 2141454B31 1814127F10 2745454539 3C4A494930 0171090503
3649494936 064949291E 0036360000 0056360000 0814224100 1414141414 0041221408 0201510906
324979413E 7E1111117E 7F49494936 3E41414122 7F4141221C 7F49494941 7F09090901 3E4149497A
7F0808087F 00417F4100 2040413F01 7F08142241 7F40404040 7F020C027F 7F0408107F 3E4141413E
7F09090906 3E4151215E 7F09192946 4649494931 01017F0101 3F4040403F 1F2040201F 3F4038403F
6314081463 0708700807 6151494543 007F414100 0204081020 0041417F00 0402010204 4040404040
0001020400 2054545478 7F48444438 3844444420 384444487F 3854545418 087E090102 0C5252523E
7F08040478 00447D4000 2040443D00 7F10284400 00417F4000 7C04180478 7C08040478 3844444438
7C14141408 081414187C 7C08040408 4854545420 043F444020 3C4040207C 1C2040201C 3C4030403C
4428102844 0C5050503C 4464544C44 0008364100 00007F0000 0041360800 1008081008
""".split()
glyphe = {chr(32 + i): list(bytes.fromhex(h)) for i, h in enumerate(ASCII)}

# Accents sur les 2 lignes du haut : (colonnes ligne 0, colonnes ligne 1)
ACCENTS = {'\u0301': ((3,), (2,)), '\u0300': ((1,), (2,)), '\u0302': ((2,), (1, 3)),
           '\u0308': ((1, 3), ()), '\u0303': ((1, 2, 4), ()), '\u030a': ((2,), (2,))}
AUTRES = {'«': '0814221422', '»': '2214221408', '°': '0006090600', '£': '487E494240',
          '±': '44445F4444', 'µ': '7C2020103C', 'ß': '7E01494936', '¿': '3048452000',
          '¡': '00007D0000', '·': '0000080000', '×': '2214081422', '÷': '08082A0808',
          'ø': '3864544C38', 'Ø': '3E6149433E', 'æ': '2454785448', 'Æ': '7E097F4941',
          '§': '004A555529', '¹': '00121F1000', '²': '0019150012', '³': '00111F0000',
          '½': '17086A5500', '¼': '1708305078', '¾': '1F08305078', '¬': '0808080838',
          '│': '00007F0000', '─': '0808080808', 'º': '0006090600', 'ı': '00447C4000',
          '█': 'FFFFFFFFFF', '■': '3E3E3E3E3E', '¯': '0101010101', '´': '0000020100',
          '¨': '0001000100', '¸': '0000A04000', '¦': '0000770000', '\xa0': '0000000000'}
for c, h in AUTRES.items(): glyphe[c] = list(bytes.fromhex(h))

def accentuer(c):
    base, marque = unicodedata.normalize('NFD', c)
    g = list(glyphe['ı' if base == 'i' else base])
    if marque == '\u0327':                      # cédille
        g[2] |= 0x80
        return g
    if base.isupper():                          # capitale tassée sur 5 lignes
        lignes = {'A': (0, 1, 4, 5, 6), 'N': (0, 2, 3, 4, 6)}.get(base, (0, 1, 3, 5, 6))
        g = [sum(((col >> l) & 1) << (k + 2) for k, l in enumerate(lignes)) for col in g]
    for ligne, cols in enumerate(ACCENTS[marque]):
        for x in cols: g[x] |= 1 << ligne
    return g

def police(chemin):
    with open(chemin, 'w', encoding='utf-8') as f:
        f.write('/* Fabriqué par ressources.py : police 5x7 (+1 ligne) de l\'aperçu, page CP850.\n'
                '   5 colonnes par caractère, bit 0 = point du haut. */\n'
                'static const unsigned char POLICE[256][5] = {\n')
        for o in range(256):
            c = bytes([o]).decode('cp850')
            if o < 32: g = [0] * 5
            elif c in glyphe: g = glyphe[c]
            elif len(unicodedata.normalize('NFD', c)) == 2: g = accentuer(c)
            else: g = [0x7F, 0x41, 0x41, 0x41, 0x7F]
            glyphe[c] = g
            f.write('    { %s },\n' % ', '.join('0x%02X' % v for v in g))
        f.write('};\n')

def dessin(n):
    """Afficheur client sur son pied, écran turquoise avec « 27 » à points."""
    e = 8                                       # suréchantillonnage
    im = Image.new('RGBA', (n * e, n * e), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    u = n * e / 32
    r = lambda x0, y0, x1, y1, q, c: d.rounded_rectangle([x0*u, y0*u, x1*u-1, y1*u-1], q*u, fill=c)
    r(13.5, 20, 18.5, 28, 0, (120, 128, 138, 255))
    r(7, 27, 25, 31, 1.5, (84, 92, 104, 255))
    r(0.5, 2, 31.5, 22, 3, (52, 59, 70, 255))
    r(1.5, 3, 30.5, 21, 2.2, (92, 101, 115, 255))
    r(3, 5, 29, 19, 1.2, (4, 26, 28, 255))
    if n >= 32:
        pas, x0, y0 = 2, 5, 5.2
        for k, c in enumerate('27'):
            for x, col in enumerate(glyphe[c]):
                for y in range(7):
                    if col >> y & 1:
                        X, Y = x0 + (k * 6 + x) * pas, y0 + y * 1.95
                        d.rectangle([X*u, Y*u, (X+1.7)*u-1, (Y+1.65)*u-1], fill=(64, 255, 214, 255))
    else:
        for y, w in ((8, 20), (13, 14)):
            d.rectangle([6*u, y*u, (6+w)*u-1, (y+2.6)*u-1], fill=(64, 255, 214, 255))
    return im.resize((n, n), Image.LANCZOS)

def icone(chemin):
    """Entrées BMP 32 bits : XP ne lit pas les entrées PNG dans un .ico."""
    images = []
    for n in (16, 24, 32, 48):
        im = dessin(n)
        corps = b''.join(im.crop((0, y, n, y + 1)).tobytes('raw', 'BGRA') for y in reversed(range(n)))
        a = im.getchannel('A').load()
        masque = b''
        for y in reversed(range(n)):
            bits = ''.join('1' if a[x, y] < 128 else '0' for x in range(n)).ljust((n + 31) // 32 * 32, '1')
            masque += int(bits, 2).to_bytes(len(bits) // 8, 'big')
        images.append((n, struct.pack('<IiiHHIIiiII', 40, n, 2 * n, 1, 32, 0,
                                      len(corps) + len(masque), 0, 0, 0, 0) + corps + masque))
    pos = 6 + 16 * len(images)
    out = struct.pack('<HHH', 0, 1, len(images))
    for n, b in images:
        out += struct.pack('<BBBBHHII', n, n, 0, 0, 1, 32, len(b), pos)
        pos += len(b)
    open(chemin, 'wb').write(out + b''.join(b for _, b in images))

police('police.h')
icone('studio.ico')
if len(sys.argv) > 1:                           # planche de contrôle
    p = Image.new('RGB', (32 * 24, 8 * 36 + 200), (4, 20, 22)); d = ImageDraw.Draw(p)
    for o in range(256):
        for x, col in enumerate(glyphe[bytes([o]).decode('cp850')]):
            for y in range(8):
                if col >> y & 1:
                    X, Y = o % 32 * 24 + x * 4 + 2, o // 32 * 36 + y * 4 + 2
                    d.rectangle([X, Y, X + 2, Y + 2], fill=(64, 255, 214))
    x = 10
    for n in (16, 24, 32, 48):
        im = dessin(n); p.paste((236, 233, 216), (x, 300, x + n*3, 300 + n*3))
        b = im.resize((n*3, n*3), 0); p.paste(b, (x, 300), b); x += n * 3 + 20
    p.save(sys.argv[1])
