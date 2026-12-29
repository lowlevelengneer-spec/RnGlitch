# Maintainer: RnGlitch contributors

pkgname=rnglitch
pkgver=0.5.1
pkgrel=1
pkgdesc="Buffered video glitcher with temporal jerks and black/centre weighted effects"
arch=('x86_64')
url="https://github.com/lowlevelengneer-spec/RnGlitch"
license=('MIT')
depends=('ffmpeg')
makedepends=('gcc' 'make')
optdepends=(
  'v4l2-utils: configure raw v4l2loopback output'
  'v4l2loopback-dkms: virtual webcam output for calls'
)
source=("$pkgname-$pkgver.tar.gz::https://github.com/lowlevelengneer-spec/RnGlitch/archive/refs/tags/v$pkgver.tar.gz")
sha256sums=('SKIP')

build() {
  cd "$pkgname-$pkgver"
  make
}

package() {
  cd "$pkgname-$pkgver"
  make DESTDIR="$pkgdir" PREFIX=/usr install
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
  install -Dm644 README.md "$pkgdir/usr/share/doc/$pkgname/README.md"
}
