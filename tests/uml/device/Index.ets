import probe from 'libharmosail.so';

@Entry
@Component
struct Index {
  @State transcript: string = '';

  aboutToAppear(): void {
    const challenge: number = AppStorage.get<number>('challenge') ?? 0;
    this.transcript = probe.check(challenge);
  }

  build() {
    Column({ space: 16 }) {
      Text('ARM64 UML 早期控制台').fontSize(24)
      Text(this.transcript).id('uml-console').fontFamily('monospace')
    }.padding(24)
  }
}
