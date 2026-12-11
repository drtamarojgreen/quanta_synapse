<?php

declare(strict_types=1);

namespace {{Project}};

/** Injected time source, replaced by a test double in tests. */
interface Clock
{
    public function now(): string;
}
