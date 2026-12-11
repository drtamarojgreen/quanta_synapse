<?php

declare(strict_types=1);

namespace {{Project}};

/** Example production code. Replace it with your own; keep the tests as a model. */
final class Calculator
{
    /** @var list<int|float> */
    private array $history = [];

    public function __construct(private readonly ?Clock $clock = null)
    {
    }

    public function add(int|float $a, int|float $b): int|float
    {
        return $a + $b;
    }

    public function divide(int|float $a, int|float $b): float
    {
        if ($b == 0) {
            throw new DivisionByZero();
        }
        return $a / $b;
    }

    public function push(int|float $value): void
    {
        $this->history[] = $value;
    }

    public function total(): int|float
    {
        return array_sum($this->history);
    }

    /** @return array{total: int|float, at: string} */
    public function stampedTotal(): array
    {
        if ($this->clock === null) {
            throw new \LogicException('no clock configured');
        }
        return ['total' => $this->total(), 'at' => $this->clock->now()];
    }
}
