<?php

declare(strict_types=1);

namespace {{Project}}\Tests\Unit;

use PHPUnit\Framework\Attributes\DataProvider;
use PHPUnit\Framework\Attributes\Test;
use PHPUnit\Framework\TestCase;
use {{Project}}\Calculator;
use {{Project}}\Clock;
use {{Project}}\DivisionByZero;

/** Unit tests: one behaviour per test, named after the behaviour. */
final class CalculatorTest extends TestCase
{
    private Calculator $calculator;
    private string $workDir;

    protected function setUp(): void
    {
        $this->calculator = new Calculator();  // fresh state for every test
        $this->workDir = sys_get_temp_dir() . '/test-' . bin2hex(random_bytes(8));
        mkdir($this->workDir);
    }

    protected function tearDown(): void
    {
        foreach (glob($this->workDir . '/*') ?: [] as $file) {
            unlink($file);
        }
        rmdir($this->workDir);
    }

    #[Test]
    public function addReturnsTheSum(): void
    {
        self::assertSame(5, $this->calculator->add(2, 3));
    }

    /** @return array<string, array{int|float, int|float}> */
    public static function pairs(): array
    {
        return [
            'small integers' => [1, 2],
            'negative and positive' => [-4, 9],
            'fractions' => [0.5, 0.25],
        ];
    }

    #[Test]
    #[DataProvider('pairs')]
    public function addIsCommutative(int|float $a, int|float $b): void
    {
        self::assertSame($this->calculator->add($a, $b), $this->calculator->add($b, $a));
    }

    #[Test]
    public function divideReturnsTheQuotient(): void
    {
        self::assertEqualsWithDelta(0.3333, $this->calculator->divide(1, 3), 0.0001);
    }

    #[Test]
    public function divideByZeroThrows(): void
    {
        $this->expectException(DivisionByZero::class);
        $this->expectExceptionMessage('division by zero');
        $this->calculator->divide(1, 0);
    }

    #[Test]
    public function stampedTotalUsesTheInjectedClock(): void
    {
        $clock = $this->createMock(Clock::class);
        $clock->expects(self::once())->method('now')->willReturn('2026-01-01T00:00:00Z');
        $calculator = new Calculator($clock);
        $calculator->push(4);
        self::assertSame(['total' => 4, 'at' => '2026-01-01T00:00:00Z'], $calculator->stampedTotal());
    }

    #[Test]
    public function filesAreWrittenToTheTestDirectory(): void
    {
        $path = $this->workDir . '/out.txt';
        file_put_contents($path, 'result');
        self::assertSame('result', file_get_contents($path));
    }
}
